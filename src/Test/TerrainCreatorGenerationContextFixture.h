#pragma once
#include "Test/TerrainCreatorContextFixture.h"

namespace cutum
{
struct TerrainCreatorGenerationContextProbe
{
  using Json=nlohmann::json;
  using Kind=TerrainCreationProducerKind;
  static void Require(bool v,const char *why){if(!v)throw std::runtime_error(why);}
  struct CustomGenerator final:IUWorldGenPipeline
  {
    explicit CustomGenerator(WorldGenContext ctx):IUWorldGenPipeline(std::move(ctx)){}
    void GenerateColumn(int x,int z) override {Ctx.World.SetBlock({x,3,z},8);}
    int SurfaceYAt(int,int) const override {return 3;}
  };
  struct CopiedOutput final:IUChunkPopulator
  {
    enum Mode {Copy,Foreign,Raw};
    UPipelineChunkPopulator &real;
    Mode mode;
    std::shared_ptr<GenerationResultSourceOwner> foreign;
    GenerationColumnSourceBank::Ticket foreignTicket;
    explicit CopiedOutput(UPipelineChunkPopulator &value,Mode selected=Copy):real(value),mode(selected)
    {if(mode==Foreign){foreign=std::make_shared<GenerationResultSourceOwner>();foreignTicket=foreign->bank.Acquire(true);}}
    ~CopiedOutput(){if(foreign)foreign->bank.Release(foreignTicket);}
    ChunkPopulateResult Populate(const ChunkPopulateRequest &r) override
    {
      if(mode==Raw){ChunkPopulateResult out;out.coord=r.chunkCoord;out.token=r.token;out.buffer.SetBlock(r.chunkCoord*CHUNK_SIZE+glm::ivec3(0,3,0),8);return out;}
      if(mode==Foreign){auto input=r;input.outputSource=GenerationColumnSourceObserver(foreign,foreignTicket);return real.Populate(input);}
      auto out=real.Populate(r);UChunkBuffer copy=out.buffer;out.buffer=std::move(copy);return out;
    }
  };
  static void Prepare(UWorld &world,const std::filesystem::path &root,glm::ivec3 coord)
  {
    CooperativeTerrainHandoffSourceProbe::Configure(world,root);
    world.Streaming->GetStreamer()->SetRequiredDataDomain(coord,0,true);
  }
  static bool Generate(UWorld &world,int x,int z)
  {return world.Streaming->GetStreamer()->OnGenerateColumn(x,z,false);}
  static TerrainColumnRead LoadStored(UWorld &world,glm::ivec3 coord)
  {return world.Streaming->GetStreamer()->OnLoadChunk(coord,4242);}
  static TerrainColumnRead LoadStoredForeign(UWorld &owner,UWorld &world,glm::ivec3 coord)
  {
    owner.Streaming->InitStreamerCallbacks(world);
    const auto result=owner.Streaming->GetStreamer()->OnLoadChunk(coord,4242);
    owner.Streaming->InitStreamerCallbacks(owner);return result;
  }
  static bool Witness(UChunkManager &chunks,Kind kind,size_t &queries)
  {
    bool okay=true;size_t attempts=SIZE_MAX;
    {observation::Scope refuse(0);for(int i=0;i<8;++i)
      {const auto s=chunks.ReadTerrainCreationSource();okay&=s.ProducerContextComplete()&&s.producer_kind==kind&&chunks.IsTerrainCreationSourceCurrent(s);
        if(kind!=Kind::None){const auto numeric=chunks.ReadTerrainAdmittedColumnSource();okay&=bool(numeric.ColumnsUpper())&&chunks.IsTerrainAdmittedColumnSourceCurrent(numeric);}
        ++queries;}
      attempts=observation::Snapshot().attempts;}
    return okay&&attempts==0;
  }
  static Json Refusal(size_t failure_at=1)
  {
    UWorld owner(nullptr,nullptr);CooperativeTerrainInputSourceProbe::Configure(owner);
    UPipelineChunkPopulator pipeline(*owner.BlockRegistry,nullptr,{});
    UChunkGenerationRegistry tokens;UChunkLoadScheduler scheduler(pipeline,tokens,true);
    UBlockWorld world;auto &chunks=world.GetChunkManager();
    const glm::ivec3 a(-23,0,31),b(-24,0,32);
    TerrainIngressState ingress;ingress.BeginTransition(&scheduler,chunks,{a,0},false);
    const auto settings=owner.GetProceduralSettings();
    Require(scheduler.RequestLoad(a,0,settings)&&scheduler.RequestLoad(b,1,settings),"two actual generation inputs admitted");
    Require(scheduler.StartQueuedGenerationWorkers(2)==2,"two actual pipeline workers started");
    CooperativeTerrainHandoffSourceProbe::ReadyGeneration(scheduler);
    const auto before=scheduler.GetGenerationOwnerSourceSnapshot();
    Require(before.ready==2&&before.retained==2&&before.source.known==2,"two owned production results before apply refusal");
    size_t calls=0;bool context_known=true;std::optional<observation::Scope> recovery;
    chunks.SetBeforeChunkAllocationFn([&]{++calls;const auto s=chunks.ReadTerrainCreationSource();context_known&=s.producer_kind==Kind::Scheduler&&s.ProducerContextComplete();if(calls==failure_at){recovery.emplace(0);throw std::bad_alloc{};}});
    bool refused=false;try{scheduler.Tick(world,2,0,0,false,std::nullopt,nullptr,&ingress);}catch(const std::bad_alloc &){refused=true;}
    const auto requests=observation::Snapshot().attempts;recovery.reset();
    chunks.SetBeforeChunkAllocationFn({});
    const auto after=scheduler.GetGenerationOwnerSourceSnapshot();
    const size_t committed=size_t(scheduler.IsCommitted(a))+size_t(scheduler.IsCommitted(b));
    const size_t expected=3-failure_at;
    const bool retained=after.ready==expected&&after.retained==expected&&after.source.known==expected&&committed==failure_at-1&&
      (scheduler.IsPending(a)||scheduler.IsCommitted(a))&&(scheduler.IsPending(b)||scheduler.IsCommitted(b));
    Json out={{"actual_refusal",refused},{"allocation_hook_calls",calls},{"context_known_before_allocation",context_known},
      {"ready_before",before.ready},{"retained_before",before.retained},{"ready_after",after.ready},{"retained_after",after.retained},
      {"both_inputs_preserved",retained},{"scope_retired",chunks.ReadTerrainCreationSource().producer_kind==Kind::None},{"earlier_committed",committed},
      {"failure_at",failure_at},{"ordinary_recovery_allocations",requests},
      {"terrain_columns_after_refusal",chunks.GetResidentTerrainColumnCount()}};
    Require(refused&&calls==failure_at&&requests==0&&chunks.GetResidentTerrainColumnCount()==failure_at-1,"actual refusal preserves earlier terrain and recovery allocates0");
    if(retained)
    {
      scheduler.Tick(world,2,0,0,false,std::nullopt,nullptr,&ingress);
      out["actual_same_results_retry"]=scheduler.IsCommitted(a)&&scheduler.IsCommitted(b)&&
        world.GetBlock(a*CHUNK_SIZE+glm::ivec3(0,3,0))==9&&world.GetBlock(b*CHUNK_SIZE+glm::ivec3(0,3,0))==9;
      Require(out["actual_same_results_retry"].get<bool>(),"same two results retry without regeneration");
    }
    out["status"]=retained&&context_known?"PASS_SCHEDULER_APPLY_REFUSAL_AND_CONTEXT":"OBSERVED_SCHEDULER_APPLY_REFUSAL_OR_CONTEXT_GAP";
    return out;
  }
  static Json HeldRefusal(const std::filesystem::path &root)
  {
    UWorld owner(nullptr,nullptr);Prepare(owner,root,{0,0,0});auto &world=owner.BlockWorld;auto &m=world.GetChunkManager();
    Require(owner.AddObject("stone",BlockCenter({1,17,1}))&&owner.AddObject("stone",BlockCenter({33,17,1})),"two actually admitted resident columns in a different Y slice");
    UPipelineChunkPopulator pipeline(*owner.BlockRegistry,nullptr,{});UChunkGenerationRegistry tokens;UChunkLoadScheduler scheduler(pipeline,tokens,true);
    const glm::ivec3 resident(0),queued(2,0,0);TerrainIngressState ingress;ingress.BeginTransition(&scheduler,m,{resident,0},false);
    const auto settings=owner.GetProceduralSettings();
    for(int i=0;i<7;++i)Require(scheduler.RequestLoad({-70-i,0,81+i},i,settings),"seven actual cold result inputs");
    Require(scheduler.RequestLoad(resident,100,settings)&&scheduler.StartQueuedGenerationWorkers(8)==8,"seven cold and one resident result own all8 slots");CooperativeTerrainHandoffSourceProbe::ReadyGeneration(scheduler);
    Require(scheduler.RequestLoad(queued,-10,settings),"queued resident continuation needs a result slot");
    const auto before=scheduler.GetGenerationOwnerSourceSnapshot();Require(before.ready==8&&before.retained==8&&before.source.known==8,"actual full8 ready source packet");
    bool known=false,refused=false;std::optional<observation::Scope> recovery;
    m.SetBeforeChunkAllocationFn([&]{const auto s=m.ReadTerrainCreationSource();known=s.producer_kind==Kind::Scheduler&&s.ProducerContextComplete();recovery.emplace(0);throw std::bad_alloc{};});
    try{scheduler.Tick(world,8,0,0,false,size_t{2},nullptr,&ingress);}catch(const std::bad_alloc &){refused=true;}
    const auto requests=observation::Snapshot().attempts;recovery.reset();m.SetBeforeChunkAllocationFn({});
    const auto after=scheduler.GetGenerationOwnerSourceSnapshot();
    Require(refused&&known&&requests==0&&after.ready==8&&after.retained==8&&after.source.known==8&&scheduler.IsPending(queued)&&
      world.GetBlock({1,17,1})==8&&world.GetBlock({33,17,1})==8&&m.ReadTerrainCreationSource().producer_kind==Kind::None,"actual held/current/queued inputs survive refusal without recovery allocation");
    scheduler.Tick(world,8,0,0,false,size_t{2},nullptr,&ingress);const auto retried=scheduler.GetGenerationOwnerSourceSnapshot();
    Require(scheduler.IsCommitted(resident)&&world.GetBlock({0,3,0})==9&&retried.retained==7&&scheduler.IsPending(queued),"resident result retries while all7 cold results and queued input remain owned");
    return {{"ready_before",8},{"ready_after_refusal",after.ready},{"retained_after_refusal",after.retained},{"ordinary_recovery_allocations",requests},
      {"same_resident_output_retried",true},{"cold_results_retained_after_retry",retried.retained},{"queued_resident_preserved",true}};
  }
  static Json Run(const std::filesystem::path &report)
  {
    Json out={{"status","FAIL"},{"cases",Json::array()},{"K02_complete",false},{"M06_complete",false}};
    TerrainPublicEditContext context;
    const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
    try
    {
      context.Init();
      Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"real generation creator content");
      const auto root=std::filesystem::path(report.string()+".data");
      {
        UWorld w(nullptr,nullptr);const glm::ivec3 c(-21,0,31);Prepare(w,root/"sync",c);auto &m=w.BlockWorld.GetChunkManager();
        const auto initial=m.ReadTerrainCreationSource();size_t witnesses=0,queries=0;bool okay=true;
        m.SetBeforeChunkAllocationFn([&]{++witnesses;okay&=Witness(m,Kind::Streamer,queries);});
        Require(Generate(w,c.x*CHUNK_SIZE,c.z*CHUNK_SIZE)&&w.BlockWorld.GetBlock(c*CHUNK_SIZE+glm::ivec3(0,3,0))==9,"actual stored synchronous callback installs production sample");
        m.SetBeforeChunkAllocationFn({});const auto final=m.ReadTerrainCreationSource();
        Require(witnesses==1&&okay&&queries==8&&final.ProducerContextComplete()&&final.producer_kind==Kind::None&&!m.IsTerrainCreationSourceCurrent(initial),"synchronous preallocation context,currentness,retirement and passive reads");
        pass("SG01",{{"preallocation_witnesses",witnesses},{"passive_queries",queries},{"ordinary_query_allocations",0},{"actual_grass_block",9}});
      }
      {
        UWorld w(nullptr,nullptr);const glm::ivec3 c(-22,0,33);Prepare(w,root/"custom",c);auto &m=w.BlockWorld.GetChunkManager();
        w.WorldGen=std::make_unique<CustomGenerator>(WorldGenContext(w.BlockWorld,*w.BlockRegistry,w.GetProceduralSettings()));
        bool unknown=false;m.SetBeforeChunkAllocationFn([&]{const auto s=m.ReadTerrainCreationSource();unknown=s.producer_kind==Kind::Unsupported&&!s.ProducerContextComplete()&&s.unscoped_cold_creation;});
        Require(Generate(w,c.x*CHUNK_SIZE,c.z*CHUNK_SIZE)&&unknown&&w.BlockWorld.GetBlock(c*CHUNK_SIZE+glm::ivec3(0,3,0))==8,"actual custom generator retains data and rejects future coverage");
        m.SetBeforeChunkAllocationFn({});Require(m.ReadTerrainCreationSource().producer_kind==Kind::None&&!m.ReadTerrainCreationSource().ProducerContextComplete(),"custom context retires while retaining unknown evidence");
      }
      {
        UWorld b(nullptr,nullptr),a(nullptr,nullptr);const glm::ivec3 c(-22,0,33);Prepare(b,root/"foreign-world-b",c);Prepare(a,root/"foreign-world-a",c);
        auto &stream=*a.Streaming;auto &m=b.BlockWorld.GetChunkManager();
        const auto ingress=stream.GetStreamer()->GetTerrainIngressSource();
        Require(ingress.Complete()&&ingress.manager==&a.BlockWorld.GetChunkManager()&&ingress.manager!=&m,"actual complete ingress belongs to other world manager");
        stream.InitStreamerCallbacks(b);bool unknown=false;
        m.SetBeforeChunkAllocationFn([&]{const auto s=m.ReadTerrainCreationSource();unknown=s.producer_kind==Kind::Unsupported&&!s.ProducerContextComplete()&&s.unscoped_cold_creation;});
        const bool generated=stream.GetStreamer()->OnGenerateColumn(c.x*CHUNK_SIZE,c.z*CHUNK_SIZE,false);
        m.SetBeforeChunkAllocationFn({});stream.InitStreamerCallbacks(a);
        Require(generated&&unknown&&b.BlockWorld.GetBlock(c*CHUNK_SIZE+glm::ivec3(0,3,0))==9&&!m.ReadTerrainCreationSource().ProducerContextComplete(),"actual foreign-world callback preserves generated data without borrowing other manager ingress");
        pass("SG02",{{"actual_custom_data_retained",true},{"unsupported_before_allocation",true},{"future_coverage_rejected",true},{"foreign_consumer_manager_rejected",true},{"foreign_world_grass_data_retained",true}});
      }
      {
        UWorld w(nullptr,nullptr);const glm::ivec3 c(-25,0,35);Prepare(w,root/"sync-refusal",c);auto &m=w.BlockWorld.GetChunkManager();
        const glm::ivec3 old(801,1,913);Require(w.AddObject("stone",BlockCenter(old)),"actual admitted old terrain before sync refusal");
        size_t queries=0;bool known=false;m.SetBeforeChunkAllocationFn([&]{known=Witness(m,Kind::Streamer,queries);throw std::bad_alloc{};});
        bool refused=false;try{(void)Generate(w,c.x*CHUNK_SIZE,c.z*CHUNK_SIZE);}catch(const std::bad_alloc &){refused=true;}
        m.SetBeforeChunkAllocationFn({});Require(refused&&known&&m.ReadTerrainCreationSource().producer_kind==Kind::None&&m.ReadTerrainCreationSource().ProducerContextComplete()&&w.BlockWorld.GetBlock(old)==8,"sync refusal retires scope and preserves old input/data");
        Require(Generate(w,c.x*CHUNK_SIZE,c.z*CHUNK_SIZE)&&w.BlockWorld.GetBlock(c*CHUNK_SIZE+glm::ivec3(0,3,0))==9,"actual same synchronous sample retries");
        w.AllowProceduralFill=false;const auto before=m.ReadTerrainCreationSource();Require(!Generate(w,1600,2400)&&m.ReadTerrainCreationSource().Same(before),"no-fill early return creates no context history");w.AllowProceduralFill=true;
        const glm::ivec3 blocked(100,0,150);m.MarkTerrainColumnReadUnresolved(blocked);const auto pending=m.ReadTerrainCreationSource();
        Require(!Generate(w,blocked.x*CHUNK_SIZE,blocked.z*CHUNK_SIZE)&&m.ReadTerrainCreationSource().Same(pending),"actual unresolved-read early return creates no scope");
        pass("SG03",{{"actual_refusal_retry",true},{"old_data_retained",true},{"early_no_fill_and_unresolved_read",true},{"passive_queries",queries}});
      }
      UWorld owner(nullptr,nullptr);CooperativeTerrainInputSourceProbe::Configure(owner);
      UPipelineChunkPopulator pipeline(*owner.BlockRegistry,nullptr,{});const auto settings=owner.GetProceduralSettings();
      {
        UChunkGenerationRegistry tokens;UChunkLoadScheduler scheduler(pipeline,tokens,true);UBlockWorld w;auto &m=w.GetChunkManager();const glm::ivec3 c(-40,0,51);
        TerrainIngressState ingress;ingress.BeginTransition(&scheduler,m,{c,0},false);
        Require(scheduler.RequestLoad(c,0,settings)&&scheduler.StartQueuedGenerationWorkers(1)==1,"actual supported asynchronous request");CooperativeTerrainHandoffSourceProbe::ReadyGeneration(scheduler);
        size_t witnesses=0,queries=0;bool okay=true;m.SetBeforeChunkAllocationFn([&]{++witnesses;okay&=Witness(m,Kind::Scheduler,queries);});
        scheduler.Tick(w,1,0,0,false,std::nullopt,nullptr,&ingress);m.SetBeforeChunkAllocationFn({});
        Require(witnesses==1&&okay&&queries==8&&scheduler.IsCommitted(c)&&w.GetBlock(c*CHUNK_SIZE+glm::ivec3(0,3,0))==9&&m.ReadTerrainCreationSource().ProducerContextComplete()&&m.ReadTerrainCreationSource().producer_kind==Kind::None,"actual token/result/source-bound asynchronous apply");
        pass("AS01",{{"preallocation_witnesses",witnesses},{"passive_queries",queries},{"ordinary_query_allocations",0},{"actual_grass_block",9}});
      }
      {
        UChunkGenerationRegistry tokens;UChunkLoadScheduler scheduler(pipeline,tokens,true);UBlockWorld w;auto &m=w.GetChunkManager();const glm::ivec3 c(-42,0,53),stale(-43,0,54),cancel(-44,0,55);
        TerrainIngressState ingress;ingress.BeginTransition(&scheduler,m,{c,0},false);
        Require(scheduler.RequestLoad(c,0,settings)&&scheduler.RequestLoad(stale,1,settings)&&scheduler.RequestLoad(cancel,2,settings)&&scheduler.StartQueuedGenerationWorkers(3)==3,"actual parked/stale/cancel inputs");CooperativeTerrainHandoffSourceProbe::ReadyGeneration(scheduler);
        tokens.Bump(stale);scheduler.Cancel(cancel);const auto before=m.ReadTerrainCreationSource();
        scheduler.Tick(w,0,0,0,false,std::nullopt,nullptr,&ingress);
        Require(m.ReadTerrainCreationSource().Same(before)&&!m.GetResidentTerrainColumnCount()&&scheduler.GetCompletedReadyCount()==1&&scheduler.IsPending(c),"budget parking and actual stale/cancel outputs create no context");
        scheduler.Tick(w,1,0,0,false,size_t{0},nullptr,&ingress);
        Require(m.ReadTerrainCreationSource().Same(before)&&scheduler.GetCompletedReadyCount()==1&&scheduler.IsPending(c),"actual full terrain parks exact result without context");
        scheduler.Tick(w,1,0,0,false,std::nullopt,nullptr,&ingress);
        Require(scheduler.IsCommitted(c)&&m.ReadTerrainCreationSource().ProducerContextComplete(),"same parked result installs after ordinary capacity returns");
        pass("AS02",{{"actual_stale_token",true},{"actual_cancel",true},{"apply_budget_parked",true},{"terrain_pressure_parked",true},{"same_result_resumed",true}});
      }
      Json foreign_variants=Json::array();
      for(const auto mode:{CopiedOutput::Copy,CopiedOutput::Foreign,CopiedOutput::Raw})
      {
        CopiedOutput copied(pipeline,mode);UChunkGenerationRegistry tokens;UChunkLoadScheduler scheduler(copied,tokens,true);UBlockWorld w;auto &m=w.GetChunkManager();const glm::ivec3 c(-46,0,57);
        TerrainIngressState ingress;ingress.BeginTransition(&scheduler,m,{c,0},false);
        Require(scheduler.RequestLoad(c,0,settings)&&scheduler.StartQueuedGenerationWorkers(1)==1,"actual copied-output request");CooperativeTerrainHandoffSourceProbe::ReadyGeneration(scheduler);
        const auto output=scheduler.GetGenerationOwnerSourceSnapshot();
        Require(mode==CopiedOutput::Raw?output.source.unknown==1:output.source.known==1,"actual returned footprint remains independent from scheduler publication binding");
        bool unknown=false;m.SetBeforeChunkAllocationFn([&]{const auto s=m.ReadTerrainCreationSource();unknown=s.producer_kind==Kind::Unsupported&&!s.ProducerContextComplete()&&s.unscoped_cold_creation;});
        scheduler.Tick(w,1,0,0,false,std::nullopt,nullptr,&ingress);m.SetBeforeChunkAllocationFn({});
        Require(unknown&&scheduler.IsCommitted(c)&&w.GetBlock(c*CHUNK_SIZE+glm::ivec3(0,3,0))==(mode==CopiedOutput::Raw?8:9)&&!m.ReadTerrainCreationSource().ProducerContextComplete(),"actual copied,foreign-owned or undeclared output preserves data but cannot borrow scheduler context");
        foreign_variants.push_back({{"mode",int(mode)},{"actual_data_retained",true},{"context_rejected",true},{"numeric_source_known",output.source.known}});
      }
      {
        // A genuine production output with no real consumer ingress also stays unsupported.
        const glm::ivec3 c(-46,0,57);UChunkGenerationRegistry bareTokens;UChunkLoadScheduler bare(pipeline,bareTokens,true);UBlockWorld bareWorld;
        Require(bare.RequestLoad(c,0,settings)&&bare.StartQueuedGenerationWorkers(1)==1,"actual missing-ingress request");CooperativeTerrainHandoffSourceProbe::ReadyGeneration(bare);bare.Tick(bareWorld,1,0);
        Require(bare.IsCommitted(c)&&!bareWorld.GetChunkManager().ReadTerrainCreationSource().ProducerContextComplete()&&bareWorld.GetBlock(c*CHUNK_SIZE+glm::ivec3(0,3,0))==9,"missing ingress retains production data without supported context");
        pass("AS03",{{"actual_copied_foreign_binding_rejected",true},{"numeric_footprint_alone_insufficient",true},{"actual_missing_ingress_rejected",true},{"actual_data_retained",true},{"actual_variants",foreign_variants}});
      }
      auto refusal=Refusal();Require(refusal["status"]=="PASS_SCHEDULER_APPLY_REFUSAL_AND_CONTEXT","actual two-result refusal and retry preserve input/context");
      refusal["second_allocation_refusal"]=Refusal(2);Require(refusal["second_allocation_refusal"]["status"]=="PASS_SCHEDULER_APPLY_REFUSAL_AND_CONTEXT","earlier committed result survives later refusal");
      refusal["held_result_refusal"]=HeldRefusal(root/"held-refusal");pass("AS04",refusal);
      const auto layout=ReadTerrainCreatorSourceLayout();
      Require(layout["state_bytes"]==48&&layout["source_bytes"]==72&&layout["manager_bytes"]==(1064+64)&&layout["world_bytes"]==(19752+sizeof(RelightRequestAdmission)+sizeof(RelightQueueInputs))&&layout["record_payload_bytes"]==240&&sizeof(TerrainCreationProducerScope)==24,"priced fixed-owner prewrite bound;record layout unchanged");
      pass("CX01",{{"layout",layout},{"scope_stack_bytes",sizeof(TerrainCreationProducerScope)},{"ingress_snapshot_value_bytes",sizeof(TerrainIngressSource)},{"new_owner_fields",0},{"new_heap_owners",0},{"passive_query_allocation_requests",0}});
      out["status"]="PASS_C04_ACTUAL_GENERATION_CREATOR_CONTEXTS";
    }
    catch(const std::exception &error){out["exception"]=error.what();}
    return out;
  }
};
}
