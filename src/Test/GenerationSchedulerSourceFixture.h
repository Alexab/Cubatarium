#pragma once
#include "Diagnostics/MemoryAccounting/SettingsTextBudget.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "World/Chunks/TerrainColumnUtil.h"
#include "World/Objects/ObjectLibrary.h"
#include <filesystem>

namespace cutum
{
struct GenerationSchedulerSourceProbe
{
  using Json=nlohmann::json;
  static void Require(bool value,const char *why)
  {if(!value){allocation_probe::refuse=false;throw std::runtime_error(why);}}
  static Json View(const UChunkLoadScheduler::GenerationOwnerSource &s)
  {return {{"counts_complete",s.CountsComplete()},{"outputs_complete",s.OutputSourcesComplete()},
    {"covered",s.covered},{"request_capacity",s.request_capacity},{"state_capacity",s.state_capacity},{"result_capacity",s.result_capacity},
    {"queued",s.queued},{"active",s.active},{"states",s.states},{"retained",s.retained},{"ready",s.ready},
    {"source_leased",s.source.leased},{"source_known",s.source.known},{"source_preparing",s.source.preparing},
    {"source_unknown",s.source.unknown},{"source_empty",s.source.empty},{"columns_sum",s.source.columns_sum},{"columns_max",s.source.columns_max}};}
  // Read only at scheduler barriers or from the owner-thread install callback.
  // Ready bytes are a subset of budget-backed output, not a second charge.
  static Json Storage(UChunkLoadScheduler &scheduler, bool installing = false)
  {
    const auto owners = scheduler.GetGenerationOwnerSourceSnapshot();
    const auto metadata = scheduler.GetMetadataStorageSnapshot();
    const auto control = scheduler.GetControlAllocationSnapshot();
    const auto ready = scheduler.InspectReadyStorage();
    const auto pool = scheduler.Pool.GetSnapshot();
    const auto dispatch = scheduler.InspectDispatchStorage();
    Require(dispatch && dispatch->pending==pool.pending && dispatch->active==pool.active &&
            dispatch->retained==owners.retained && dispatch->workers==pool.workers,
            "typed generation dispatch at stable scheduler barrier");
    const auto tick = scheduler.GetTickBatchStorageSnapshot();
    const size_t reserved = scheduler.BufferReservedBytes();
    Require(owners.CountsComplete() && ready.ready == owners.ready &&
            ready.slots.supported && ready.backing.supported && ready.ready_budget_backing.supported &&
            ready.capacity == owners.result_capacity &&
            scheduler.SettingsPayloadBytes() <= scheduler.SettingsPayloadLimit() &&
            reserved <= scheduler.BufferBudgetLimit(), "generation owner capacities and source storage");
    if (ready.live_budget_backing)
      Require(ready.ready_budget_backing.requested == ready.backing.requested &&
              ready.backing.requested <= *ready.live_budget_backing &&
              *ready.live_budget_backing <= reserved, "generation output subset within reserved backing");
    return {{"owners",View(owners)},{"metadata",metadata.containers.live_bytes},
            {"pending_strings",metadata.pending_string_capacity_bytes},{"controls",control.live_bytes},
            {"settings",scheduler.SettingsPayloadBytes()},{"settings_limit",scheduler.SettingsPayloadLimit()},
            {"reserved",reserved},{"buffer_limit",scheduler.BufferBudgetLimit()},
            {"tracked",ready.live_budget_backing.has_value()},{"live",ready.live_budget_backing.value_or(0)},
            {"ready_bytes",ready.backing.requested},{"slots",ready.slots.requested},
            {"slot_width",sizeof(UChunkLoadScheduler::PendingResult)},
            {"tick_count",installing ? tick.count : 0},{"tick_capacity_bytes",installing ? tick.capacity_bytes : 0},
            {"pool_workers",pool.workers},{"running",pool.active},{"waiting",pool.pending},
            {"dispatch_inline",dispatch->inlineSize},
            {"pool_queue_bytes",scheduler.Pool.GetQueueAllocationSnapshot().live_bytes}};
  }
  struct Fixture
  {
    std::shared_ptr<UBlockDefinitionStorage> definitions=std::make_shared<UBlockDefinitionStorage>();
    UBlockRegistry registry;UObjectLibrary objects;UPipelineChunkPopulator real;
    Fixture():registry(nullptr,definitions),real(registry,&objects,{})
    {
      Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&
        UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"production source fixture content");
      BlockDefinition stone;stone.Name="stone";stone.Physics=BlockPhysicsProfile::Solid();
      definitions->ReplaceAll({{7,stone}},{{"stone",7},{"bedrock",7},{"dirt",7},{"grass",7}});Load(true);
    }
    void Load(bool wide)
    {
      namespace fs=std::filesystem;const auto dir=fs::temp_directory_path()/("cubatarium-scheduler-source-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
      Require(fs::create_directory(dir),"isolated source prefab");const auto file=dir/"fire_patch.json";
      std::ofstream out(file);out<<(wide?
        R"({"blocks":[{"dx":0,"dy":0,"dz":0,"type":"stone"},{"dx":0,"dy":1,"dz":0,"type":"stone"},{"dx":-34,"dy":0,"dz":-16,"type":"stone"},{"dx":24,"dy":0,"dz":20,"type":"stone"}]})":
        R"({"blocks":[{"dx":0,"dy":0,"dz":0,"type":"stone"},{"dx":0,"dy":1,"dz":0,"type":"stone"}]})");out.close();
      objects.Load(dir.string(),registry);fs::remove(file);fs::remove(dir);
    }
    static ProceduralSettings Settings(bool flat=false)
    {
      ProceduralSettings s;s.Generator=flat?ProceduralGenerator::Flat:ProceduralGenerator::Overworld;
      s.MinHeight=0;s.MaxHeight=64;s.SeaLevel=0;s.Seed=41;s.WorldGenProfileVersion=3;s.TerrainBackendMode=TerrainBackend::Heightmap;
      s.Ravines.enabled=false;s.FillWater=s.FillLava=false;s.FillFire=true;
      s.EnableTrees=s.EnableGroundCover=s.EnableDecoration=s.EnableStructures=s.EnableOres=s.EnableCaves=false;return s;
    }
  };
  struct Wrapper final:IUChunkPopulator
  {
    UPipelineChunkPopulator &real;std::array<std::atomic<int>,8> homeCalls{};
    std::atomic<int> calls{};std::atomic<uint32_t> seed{};std::atomic<bool> refuseOnce{true};catalog_queue_test::Gate gate;
    std::atomic<bool> gateEntered{false};
    explicit Wrapper(UPipelineChunkPopulator &p):real(p){}
    ChunkPopulateResult Populate(const ChunkPopulateRequest &r) override
    {
      ++calls;seed=r.settings.Seed;
      if(r.chunkCoord.x==400&&refuseOnce.exchange(false))throw std::bad_alloc{};
      auto out=real.Populate(r);
      if(r.chunkCoord.x>=10&&r.chunkCoord.x<18&&homeCalls[r.chunkCoord.x-10]++==0)
      {
        const glm::ivec3 cell(r.chunkCoord.x*CHUNK_SIZE,0,-CHUNK_SIZE);
        Require(out.buffer.GetGenerationColumnWriteSource().Contains(UChunkManager::WorldToChunk(cell)),"controlled border inside actual production declaration");
        out.buffer.SetBlock(cell,7);
      }
      if(r.chunkCoord.x==500 || (r.chunkCoord.x==17 && !gateEntered.exchange(true)))gate.Pause();
      return out;
    }
  };
  static void Wait(UChunkLoadScheduler &s)
  {Require(s.Pool.WaitIdleFor(std::chrono::seconds(10)),"actual scheduler workers finish without draining ready ownership");}
  static GenerationColumnSourceObserver Observer(UChunkLoadScheduler &s,glm::ivec3 coord)
  {
    GenerationColumnSourceObserver out;
    s.Completed.InspectStorage([](size_t){},[&](const auto &p){if(p.result.coord==coord)out={s.ResultSources,p.resultSlot->ticket};});
    Require(!out.owner.expired(),"actual retained result observer ticket");return out;
  }
  static Json StockQueue(Fixture &f)
  {
    UChunkGenerationRegistry tokens;
    const auto workers = std::make_unique<catalog_queue_test::Gate[]>(4);
    UChunkLoadScheduler s(f.real, tokens, true);
    const auto settings = Fixture::Settings();
    for (int i=0; i<7; ++i)
    {
      Require(s.RequestLoad({10+i,0,0},i,settings) && s.StartQueuedGenerationWorkers(1)==1,
              "stock ready predecessor");
      Wait(s);
    }
    const size_t count = s.Pool.GetWorkerCount();
    Require(count && count<=4, "stock worker pool profile");
    struct Resume {
      catalog_queue_test::Gate *gates;
      size_t count;
      void Open() const { for (size_t i=0; i<count; ++i) gates[i].Release(); }
      ~Resume(){ Open(); }
    } resume{workers.get(),count};
    for (size_t i=0; i<count; ++i)
    {
      s.Pool.Enqueue([gate=&workers[i]]{gate->Pause();});
      workers[i].Wait();
    }
    Require(s.RequestLoad({17,0,0},7,settings) && s.RequestLoad({18,0,0},8,settings) &&
            s.StartQueuedGenerationWorkers(2)==1, "eighth physical lease blocks ninth stock request");
    const auto plan = s.GetAdmittedGenerationOutputSourceSnapshot();
    const auto pending = Storage(s);
    Require(plan.ColumnsUpper() && plan.leased==8 && plan.finalized==7 && plan.planned==1 &&
            plan.columns>=192 && s.IsAdmittedGenerationOutputSourceCurrent(plan) &&
            pending["waiting"]==1 && pending["owners"]["queued"]==1 &&
            pending["owners"]["ready"]==7, "pre-dispatch stock output footprint");
    s.Pool.Enqueue([]{});
    Require(!s.InspectDispatchStorage(),"unrelated pending callable is not a generation task");
    resume.Open();
    Wait(s);
    const auto ready = s.GetAdmittedGenerationOutputSourceSnapshot();
    Require(!s.IsAdmittedGenerationOutputSourceCurrent(plan) && ready.ColumnsUpper()==192 &&
            ready.finalized==8 && !ready.planned && s.IsAdmittedGenerationOutputSourceCurrent(ready),
            "actual output replaces planned extent exactly once");
    const auto full = Storage(s);
    s.CancelAllPending();
    Require(!s.IsAdmittedGenerationOutputSourceCurrent(ready) &&
            s.GetAdmittedGenerationOutputSourceSnapshot().ColumnsUpper()==0 &&
            !s.BufferReservedBytes() && !s.SettingsPayloadBytes() &&
            !UPipelineAdmission::Get().WorkSlotsInUse(), "retire all stock scheduler owners");
    return {{"planned_columns",plan.columns},{"final_columns",ready.columns},
            {"pending",pending},{"full",full},{"retired",Storage(s)}};
  }
  static Json Pressure(Fixture &f)
  {
    Wrapper pop(f.real);UChunkGenerationRegistry tokens;UChunkLoadScheduler s(pop,tokens,true);UBlockWorld world;
    auto &chunks=world.GetChunkManager();const auto cell=[](glm::ivec3 c){return glm::ivec3(c.x*CHUNK_SIZE,0,c.z*CHUNK_SIZE);};
    for(int x=7;x<=19;++x)for(int z=-1;z<=2;++z)if(!(z==-1&&x>=10&&x<=17))world.SetBlock(cell({x,0,z})+glm::ivec3(1,0,1),7);
    world.SetBlock({1,0,1},7);const auto rich=Fixture::Settings(),flat=Fixture::Settings(true);
    Json storage;
    const glm::ivec3 recycled(17,0,0),resident(0),cold(2,0,0);uint64_t token{};auto requested=std::chrono::steady_clock::time_point{};
    for(int i=0;i<8;++i)
    {
      const glm::ivec3 coord(10+i,0,0);Require(s.RequestLoad(coord,i,rich,{2,3},true,9500+i),"actual rich request admission");
      if(coord==recycled){const auto &p=s.QueuedRequests.at(coord);token=p.token.sequence;requested=p.requestedAt;}
      Require(s.StartQueuedGenerationWorkers(1)==1,"actual rich worker start");
      if (coord == recycled)
      {
        struct Resume { catalog_queue_test::Gate &gate; ~Resume(){gate.Release();} } resume{pop.gate};
        pop.gate.Wait();
        Require(s.RequestLoad(cold,-2,flat) && s.RequestLoad(resident,-1,flat),
                "cold/resident continuation admitted");
        Require(s.StartQueuedGenerationWorkers(1)==0 && s.GetPendingQueueCount()==2,
                "ninth output waits for a physical result slot");
        storage["mixed"] = Storage(s);
        const auto &mixed = storage["mixed"];
        Require(mixed["running"]==1 && mixed["owners"]["ready"]==7 &&
                mixed["owners"]["retained"]==8 && mixed["live"]>mixed["ready_bytes"],
                "seven ready buffers coexist with an active generated result");
      }
      Wait(s);
    }
    const auto full=s.GetGenerationOwnerSourceSnapshot();
    Require(full.CountsComplete()&&full.OutputSourcesComplete()&&full.retained==8&&full.ready==8&&full.source.known==8&&
      full.source.columns_sum==192&&full.source.columns_max==24,"all8 actual production source leases ready");
    auto old=Observer(s,recycled);
    storage["full"] = Storage(s);
    const auto limit=chunks.GetResidentTerrainColumnCount();s.Tick(world,1,1,0,false,limit);
    const auto pressure=s.GetGenerationOwnerSourceSnapshot();
    Require(pressure.retained==7&&pressure.source.leased==7&&pressure.source.known==7&&s.GetPendingQueueCount()==3&&
      chunks.GetResidentTerrainColumnCount()==limit,"actual pressure returns one exact result/source lease");
    storage["pressure"] = Storage(s);
    const auto &parked=s.QueuedRequests.at(recycled);
    Require(parked.settings->value.Seed==41&&parked.token.sequence==token&&parked.requestedAt==requested&&parked.demandId==9507&&
      parked.blockedColumn&&parked.columnOrigin==glm::ivec2(2,3),"returned original immutable request identity");
    auto changed=rich;changed.Seed=500;Require(s.RequestLoad(recycled,-3,changed,{8,7},true,30000),"priority refresh coalesces");
    std::optional<UChunkLoadScheduler::GenerationOwnerSource> batch;
    s.SetMarkDirtyFn([&](glm::ivec3 c,int,int,bool){if(c==resident){batch=s.GetGenerationOwnerSourceSnapshot();storage["install"]=Storage(s,true);}});
    s.Tick(world,1,1,0,false,limit);Wait(s);s.Tick(world,1,0,0,false,limit);
    Require(s.IsCommitted(resident)&&batch&&batch->CountsComplete()&&batch->OutputSourcesComplete()&&batch->retained==8&&
      batch->source.leased==8&&batch->source.known==8,"resident progress and actual borrowed Tick batch keep source leases");
    for(int i=0;i<4;++i)s.Tick(world,1,1,0,false,limit);
    Require(pop.calls==9&&s.GetPendingQueueCount()==2,"blocked work does not regenerate without new space");
    f.Load(false);int freed=0;
    for(int x=7;x<=9&&freed<8;++x)for(int z=0;z<=2&&freed<8;++z){chunks.RemoveChunk({x,0,z});++freed;}
    for(int x=10;x<18;++x)world.SetBlock(cell({x,0,-1})+glm::ivec3(1,0,1),7);
    Require(chunks.GetResidentTerrainColumnCount()==limit,"same-count neighbor transition");
    s.Tick(world,0,1,0,false,limit);Wait(s);const auto reused=s.GetGenerationOwnerSourceSnapshot();
    Require(reused.OutputSourcesComplete()&&reused.retained==8&&reused.source.known==8&&reused.source.columns_sum==169&&pop.seed==41,
      "original settings and recaptured narrow prefab source recomputed at actual producer");
    storage["recaptured"] = Storage(s);
    old.Unknown();const auto afterOld=s.GetGenerationOwnerSourceSnapshot();
    Require(afterOld.OutputSourcesComplete()&&afterOld.source.columns_sum==reused.source.columns_sum,"retired exact observer cannot change reused slot");
    s.Tick(world,1,0,0,false,limit);Require(s.IsCommitted(recycled)&&tokens.Current(recycled).sequence==token&&
      chunks.GetResidentTerrainColumnCount()==limit,"original recycled successor installs at same terrain count");
    std::vector<glm::ivec3> remove;chunks.ForEachChunk([&](const UChunk &c){const auto coord=c.GetCoord();if(coord.x==0&&coord.z==0)remove.push_back(coord);});
    for(auto c:remove)chunks.RemoveChunk(c);
    Require(!chunks.HasResidentTerrainColumn(resident),"real resident column fully evicted");
    s.Tick(world,0,1,0,false,limit);Wait(s);s.Tick(world,1,0,0,false,limit);
    Require(s.IsCommitted(cold)&&chunks.GetResidentTerrainColumnCount()==limit,"original cold successor resumes");
    s.CancelAllPending();const auto retired=s.GetGenerationOwnerSourceSnapshot();
    Require(retired.CountsComplete()&&retired.OutputSourcesComplete()&&!retired.retained&&!retired.source.leased&&
      !s.BufferReservedBytes()&&!s.SettingsPayloadBytes()&&s.Completed.DiscardedOverflow()==0,"all payload/source/settings leases retire");
    storage["retired"] = Storage(s);return {{"storage",storage},{"full",View(full)},{"pressure",View(pressure)},{"batch",View(*batch)},{"recaptured",View(reused)},
      {"retired",View(retired)},{"old_seed",41},{"new_prefab_bound",1},{"calls",pop.calls.load()},
      {"same_slot_stale_observer_rejected",true},{"resident_and_cold_successors",true}};
  }
  static int Run(const char *path)
  {
    if(std::filesystem::exists(path))return 2;Json report={{"schema","generation-scheduler-source-n10-ii.v1"},
      {"boundary_checks",Json::array()},{"checks",Json::array()},{"whole_N_qualified",false}};int code=1;
    try
    {
      struct Empty final:IUChunkPopulator {ChunkPopulateResult Populate(const ChunkPopulateRequest &r)override{ChunkPopulateResult x;x.coord=r.chunkCoord;x.token=r.token;return x;}} empty;
      UChunkGenerationRegistry tokens;UChunkLoadScheduler s(empty,tokens);const auto settings=Fixture::Settings(true);
      Require(s.RequestLoad({1,0,0},0,settings),"actual first request");const auto boundary=s.GetGenerationOwnerSourceSnapshot();
      const bool values=s.GetPendingQueueCount()==1&&s.ActiveTokens.size()==1&&s.States.size()==1;
      const bool caps=s.MetadataCapacity==2048&&s.kMaxActiveGenerationRequests==1024&&s.kMaxRetainedGenerationResults==8;
      report["boundary_checks"]={values,caps,boundary.CountsComplete()};report["boundary"]=View(boundary);
      Require(values&&caps&&boundary.CountsComplete(),"actual configured state-capacity source boundary");
      const auto pass=[&](const char *id,Json detail){report["checks"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
      for(int i=2;i<=1024;++i)Require(s.RequestLoad({i,0,0},i,settings),"all1024 actual active request slots");
      Require(!s.RequestLoad({1025,0,0},0,settings),"actual1025 request refused");auto changed=settings;changed.Seed=999;
      Require(s.RequestLoad({1,0,0},-1,changed)&&s.QueuedRequests.at({1,0,0}).settings->value.Seed==41,"existing coalesced request preserves old settings");
      const auto full=s.GetGenerationOwnerSourceSnapshot();Require(full.CountsComplete()&&full.queued==1024&&full.active==1024,"full request source cap");
      report["requested"] = Storage(s);
      s.SetMetadataCapacity(0);const auto below=s.GetGenerationOwnerSourceSnapshot();Require(!below.CountsComplete()&&below.states==1024,"configured below live cannot claim cap");s.SetMetadataCapacity(2048);
      pass("G05.1",{{"full",View(full)},{"below_live",View(below)}});
      allocation_probe::attempts=0;allocation_probe::admitted_before_refusal=0;allocation_probe::refuse=true;
      for(int i=0;i<8;++i)Require(s.GetGenerationOwnerSourceSnapshot().CountsComplete(),"persistent-refusal source metadata");
      allocation_probe::refuse=false;Require(!allocation_probe::attempts,"scheduler source requests0");
      pass("G05.4",{{"queries",8},{"query_requests",0},{"actual_omission_boundary",true}});s.CancelAllPending();
      allocation_probe::measured_requests=allocation_probe::measured_bytes=0;allocation_probe::measure=true;
      auto reference=std::make_shared<GenerationResultSourceOwner>();allocation_probe::measure=false;
      const auto bankBytes=allocation_probe::measured_bytes;
      Require(allocation_probe::measured_requests==1&&bankBytes==AllocatorOwnerCensus::RequestWidths()[8]&&
        !s.ControlMemory->GetSnapshot().live_bytes&&s.RetainedResults.get()==&s.ResultSources->count&&
        s.GenerationSources.get()==&s.ResultSources->bank&&!s.RetainedResults.owner_before(s.GenerationSources)&&
        !s.GenerationSources.owner_before(s.RetainedResults),"same actual persistent counter/source coallocation charged once,transient controls0");
      Fixture fixture;auto root=std::make_shared<GenerationResultSourceOwner>();
      auto bank=std::shared_ptr<GenerationColumnSourceBank>(root,&root->bank);auto ticket=bank->Acquire(true);
      ChunkPopulateRequest r{};r.settings=Fixture::Settings();r.content=CaptureWorldGenContentSnapshot();r.outputSource={root,ticket};
      const auto preparing=bank->Read();Require(preparing.leased==1&&preparing.preparing==1&&!preparing.columns_sum,"trusted no-output-before-declaration state");
      auto actual=fixture.real.Populate(r);const auto declared=bank->Read();Require(declared.known==1&&declared.columns_sum==24,"actual producer publishes before output writes");
      UChunkBuffer copy(actual.buffer);copy.SetBlock({1000,0,0},7);Require(bank->Read().known==1,"independent copy has no publisher binding");
      actual.buffer.SetBlock({1000,0,0},7);const auto invalid=bank->Read();Require(invalid.unknown==1&&!invalid.known,"actual public writer publishes unknown");
      UBlockWorld preserved;actual.buffer.ApplyTo(preserved);Require(preserved.GetBlock({1000,0,0})==7,"source invalidation preserves actual data");
      auto observer=GenerationColumnSourceObserver(root,ticket);bank->Release(ticket);auto successor=bank->Acquire(true);
      bank->Publish(successor,GenerationColumnWriteSource::From({},WorldGenWriteExtent{}));observer.Unknown();
      Require(bank->Read().known==1&&bank->Read().columns_sum==1,"exact old observer ticket rejected after reuse");bank->Release(successor);bank.reset();root.reset();
      Require(observer.owner.expired(),"weak observer does not retain bank");observer.Unknown();
      pass("G05.3",{{"preparing",preparing.preparing},{"declared",declared.columns_sum},{"actual_invalidated",invalid.unknown},{"weak_and_ticket_controls",true}});
      report["stock"] = StockQueue(fixture);
      auto pressure=Pressure(fixture);pass("G05.2",{{"tracked_bank_bytes",bankBytes},{"fixed_slots",8},{"full",pressure["full"]},{"batch",pressure["batch"]}});
      pass("G06.1",pressure);pass("G06.2",{{"old_seed",41},{"recaptured_bound",1},{"stale_observer_rejected",true}});
      Wrapper pop(fixture.real);UChunkGenerationRegistry retryTokens;UChunkLoadScheduler retry(pop,retryTokens,true);UBlockWorld retryWorld;
      Require(retry.RequestLoad({400,0,0},0,settings),"original ordinary-refusal request");retry.Tick(retryWorld,0,1);Wait(retry);
      const auto refused=retry.GetGenerationOwnerSourceSnapshot();Require(refused.retained==1&&refused.source.empty==1,"physical empty result after refusal,not unknown-as-zero");
      retry.Tick(retryWorld,0,0);Require(retry.GetState({400,0,0})==ChunkLoadState::Requested&&!retry.GetRetainedGenerationResultCount(),"ordinary pressure return retains same request");
      retry.Tick(retryWorld,0,1);Wait(retry);retry.Tick(retryWorld,1,0);Require(retry.IsCommitted({400,0,0})&&pop.calls==2,"same request retries without new ingress");retry.CancelAllPending();
      auto large=settings;
      large.SeedText.assign(4096,'w');
      const auto textBefore=GenerationTextStorage::Read();
      const auto expectedText=2*FreshSettingsTextBound(large);
      Require(retry.RequestLoad({500,0,0},0,large),"active cancellation request");
      const auto queuedText=GenerationTextStorage::Read();
      Require(queuedText.scheduled==textBefore.scheduled+expectedText &&
          queuedText.snapshots==textBefore.snapshots+1 && !textBefore.Current(),"scheduler snapshot and request text");
      Require(retry.StartQueuedGenerationWorkers(1)==1,"active cancellation worker");pop.gate.Wait();
      struct Release {catalog_queue_test::Gate &gate;~Release(){gate.Release();}} release{pop.gate};
      report["active"] = Storage(retry);
      retry.Cancel({500,0,0});const auto cancelled=retry.GetGenerationOwnerSourceSnapshot();
      Require(cancelled.CountsComplete()&&cancelled.retained==1&&cancelled.source.leased==1&&cancelled.source.unknown==1&&retry.BufferReservedBytes()>0,"cancelled physical owner retains source and buffer charge");
      report["cancelled"] = Storage(retry);
      const auto cancelText=GenerationTextStorage::Read();
      Require(cancelText.scheduled==queuedText.scheduled && cancelText.snapshots==queuedText.snapshots,
          "physical worker still holds cancelled settings");
      pop.gate.Release();Wait(retry);auto expired=Observer(retry,{500,0,0});retry.Tick(retryWorld,1,0);retry.CancelAllPending();
      const auto retired=retry.GetGenerationOwnerSourceSnapshot();Require(!retired.retained&&!retired.source.leased&&!retry.BufferReservedBytes()&&!retry.SettingsPayloadBytes(),"all physical retry/cancel owners retire");
      report["released"] = Storage(retry);
      const auto doneText=GenerationTextStorage::Read();
      Require(doneText.scheduled==textBefore.scheduled && doneText.snapshots==textBefore.snapshots &&
          !cancelText.Current() && doneText.Current(),"scheduler text retired");
      report["job_text"]={textBefore.scheduled,queuedText.scheduled,cancelText.scheduled,doneText.scheduled,expectedText};
      pass("G06.3",{{"refused",View(refused)},{"cancelled",View(cancelled)},{"same_request_retry",true},{"retired",View(retired)}});
      pass("G06.4",{{"retired",View(retired)},{"same_slot_and_expiry",true},{"bank_root_separately_tracked",true}});
      report.update({{"status","PASS_SCOPED_N10_II_G05_G06_SOURCE_AND_OWNER_LIMITS"},{"failures",0},{"N10_complete",false}});code=0;
    }
    catch(const std::exception &error)
    {allocation_probe::refuse=false;report.update({{"status","FAIL"},{"failures",1},{"exception",error.what()}});}
    std::ofstream out(path,std::ios::binary);out<<report.dump(2)<<'\n';out.close();std::cout<<report["status"]<<'\n';return out?code:2;
  }
};
}
