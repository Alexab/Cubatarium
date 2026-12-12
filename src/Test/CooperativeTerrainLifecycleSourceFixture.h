#pragma once
#include "Test/CooperativeTerrainHandoffSourceFixture.h"

namespace cutum
{
struct CooperativeTerrainLifecycleSourceProbe
{
  using Json=nlohmann::json;using Session=UWorldCooperativeSession;
  static Json RunSeedSealStorage();
  static Json RunQueueStorage();
  static Json RunQueueIngress(const std::filesystem::path &report);
  static Json RunQueueProfile(const std::filesystem::path &report);
  static Json RunCatalogWorkers(const std::filesystem::path &report);
  static Json RunDirect(const std::filesystem::path &report);
  static Json RunRetention(const std::filesystem::path &report);
  static Json RunIndexedCoarseBounds(const std::filesystem::path &report);
  static Json RunRelightRetryHandoff(const std::filesystem::path &report);
  static Json RunRelightIdBoundary(const std::filesystem::path &report);
  static Json RunRelightProducerBound(const std::filesystem::path &report);
  static Json RunRelightCaptureInputDomain(const std::filesystem::path &report);
  static Json RunRelightRequestAdmission(const std::filesystem::path &report);
  static Json RunTerrainBoundCoverage(const std::filesystem::path &report);
  static Json RunTerrainPublicAdmission(const std::filesystem::path &report);
  static Json RunMetadata(const std::filesystem::path &report);
  static Json RunMetadataQueueBound(const std::filesystem::path &report);
  static Json RunMetadataIoQueueBound(const std::filesystem::path &report);
  static Json RunDeferredAdmission(const std::filesystem::path &report);
  static Json RunMarkerAdmission(const std::filesystem::path &report);
  static Json RunMetadataUnion(const std::filesystem::path &report);
  static Json RunRetrySample(const std::filesystem::path &report);
  static Json RunRecordBirth(const std::filesystem::path &report);
  static Json RunRecordSourceLifecycle(const std::filesystem::path &report,bool enforce);
  static Json RunWorldRecordWriters(const std::filesystem::path &report,int selected=-1,int prefix=-1);
  static Json RunRecordWriterProvenance(const std::filesystem::path &report);
  static Json RunFlowRecordWriters(const std::filesystem::path &report,int selected=-1,int prefix=-1);
  static Json RunFlowSourceContexts(const std::filesystem::path &report);
  static Json RunCoordinatorSourceContexts(const std::filesystem::path &report);
  static Json RunNativeRecordWriter(const std::filesystem::path &report,const std::string &kind,const std::string &profile,int prefix);
  static Json RunEnclosureRecordWriter(const std::string &kind,const std::string &profile,int prefix);
  static void Require(bool okay,const char *why){if(!okay)throw std::runtime_error(why);}
  struct IoIdle
  {
    bool idle{true},flags{false};size_t pools{};
    void Pool(const char *name,const UJobThreadPool &pool,size_t)
    {const auto s=pool.GetSnapshot();idle&=!s.pending&&!s.active;flags|=std::string_view(name)=="io-light-flags";++pools;}
    void Io(const UAsyncChunkIO *io){if(io)io->InspectJobPools(*this);}
    template<class T>void BlockCatalog(const T &){}
  };
  static size_t ReadyAllIo(UWorld &world)
  {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(15);
    for(;;){IoIdle s;world.Persistence->InspectCatalogDomain(s);Require(s.flags,"actual dedicated flags worker pool is covered");
      if(s.idle)return s.pools;Require(std::chrono::steady_clock::now()<deadline,"all actual IO workers complete within existing deadline");
      std::this_thread::sleep_for(std::chrono::milliseconds(1));}
  }
  static CooperativeTerrainHandoffSource View(UWorld &world)
  {
    const auto s=world.Streaming->ReadCooperativeTerrainHandoffSource(world);
    if(!s.ColumnsUpper()||!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,s))
      throw std::runtime_error("actual current lifecycle source "+Json{{"covered",s.covered},{"owned",s.owned_service},{"empty",s.inactive_empty},
        {"io",s.io.Complete()},{"ingress",s.ingress.Complete()},{"input",s.input.Complete()},{"worker",s.worker.Complete()},
        {"callbacks",s.callbacks_known},{"frame",s.frame},{"stream_revision",s.streaming_revision},{"operation_revision",s.operation_revision}}.dump());
    return s;
  }
  static size_t Queries(UWorld &world,bool supported)
  {
    const auto before=world.Streaming->ReadCooperativeTerrainHandoffSource(world).ColumnsUpper();
    const auto clock=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto refs=clock.use_count();
    const auto registry_refs=world.BlockRegistry?world.BlockRegistry->GetLifetimeIdentity().use_count():0;
    bool okay=bool(before)==supported;size_t attempts=SIZE_MAX;
    {observation::Scope refuse(0);for(int i=0;i<8;++i){const auto s=world.Streaming->ReadCooperativeTerrainHandoffSource(world);okay&=s.ColumnsUpper()==before&&world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,s)==supported;}attempts=observation::Snapshot().attempts;}
    Require(okay&&!attempts&&clock.use_count()==refs&&(!world.BlockRegistry||world.BlockRegistry->GetLifetimeIdentity().use_count()==registry_refs),"eight active/inactive/unknown lifecycle queries allocate0 and preserve strong owners");return attempts;
  }
  static Json Run(const std::filesystem::path &report)
  {
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual lifecycle fixture content");
    const auto root=std::filesystem::path(report.string()+".data-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    UWorld world(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(world,root/"main");
    const glm::ivec3 edit(-2000,15,2000);world.BlockWorld.SetBlock(edit,8);world.Streaming->GetStreamer()->SetRequiredDataDomain({0,0,0},0,false);
    world.BeginCooperativeSave(world.GetWorldFolderPath());const auto first=world.Streaming->ReadCooperativeTerrainHandoffSource(world);
    const std::array<bool,3> boundary{world.Streaming.get()==first.streaming&&world.CoopSession.get()==first.operation&&world.Persistence.get()==first.persistence,
      world.BlockWorld.GetBlock(edit)==8&&world.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount()==1,
      first.ColumnsUpper().has_value()&&world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,first)};
    if(boundary!=std::array<bool,3>{true,true,true})return {{"schema","cooperative-terrain-lifecycle-k06.v1"},{"status","FAIL"},
      {"exception","actual current world lifecycle ownership boundary"},{"boundary_checks",boundary},{"boundary_data_preserved",boundary[1]},{"N12_complete",false}};
    auto forged=first;forged.persistence=&world;auto frame_forged=first;++frame_forged.frame;
    Require(!forged.Complete()&&!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,frame_forged),"forged actual persistence/frame association rejects");
    {
      UWorldStreaming rogue;rogue.EnsureStreamer(world.BlockWorld,*world.BlockRegistry,world.WorldSeed,world.GetProceduralSettings());
      rogue.InitStreamerCallbacks(world);rogue.GetStreamer()->SetRequiredDataDomain({0,0,0},0,false);
      Require(!rogue.ReadCooperativeTerrainHandoffSource(world).ColumnsUpper()&&!rogue.IsCooperativeTerrainHandoffSourceCurrent(world,first),"a lookalike service using the same actual world cannot replace its owned streaming root");
    }

    // Same physical bank across all three real operation resets.
    world.BeginCooperativeCreate("unused-lifecycle-create",false);auto &op=*world.CoopSession;
    op.InitGenerationGrid(world,true);op.AdvanceParallelGeneration(world,4);CooperativeTerrainWorkerSourceProbe::Wait(op);
    auto escaped=op.ParallelGen->Completed.DrainAll();Require(escaped.size()==8,"actual eight escaped lifecycle families");
    const auto *birth=op.WorkerSources.get();auto prior=View(world);int reset_cases=0;
    for(int kind=0;kind<3;++kind)
    {
      if(kind==0)world.BeginCooperativeSave(world.GetWorldFolderPath());
      else if(kind==1){world.BeginCooperativeLoad(world.GetWorldFolderPath());Require(!world.Streaming->ReadCooperativeTerrainHandoffSource(world).ColumnsUpper(),"unscanned new load stays unknown");op.Cancel();}
      else world.BeginCooperativeCreate("unused-lifecycle-create",false);
      Require(op.WorkerSources.get()==birth&&op.WorkerSources->bank.Read().leased==8&&!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,prior),"real Begin retains all old physical families and invalidates old operation");
      op.InitGenerationGrid(world,true);op.AdvanceParallelGeneration(world,1);
      Require(!op.Gen.GenChunkScheduleIndex&&View(world).worker.outputs.leased==8&&world.BlockWorld.GetBlock(edit)==8,"operation reset cannot admit a ninth family or discard the predecessor edit");prior=View(world);++reset_cases;
    }
    bool refused=false;{observation::Scope deny(0);try{world.BeginCooperativeSave(world.GetWorldFolderPath());}catch(const std::bad_alloc &){refused=true;}}
    Require(refused&&op.WorkerSources.get()==birth&&op.WorkerSources->bank.Read().leased==8&&world.BlockWorld.GetBlock(edit)==8,"refused operation reset keeps the actual old bank and all data");
    world.BeginCooperativeSave(world.GetWorldFolderPath());op.InitGenerationGrid(world,true);
    escaped.front().buffer.Clear();escaped.front().cooperativeSourceLease.reset();op.AdvanceParallelGeneration(world,1);CooperativeTerrainWorkerSourceProbe::Wait(op);
    Require(op.Gen.GenChunkScheduleIndex==1&&op.WorkerSources.get()==birth&&View(world).worker.outputs.leased==8,"one actual last retirement admits one successor after operation retry");
    escaped.clear();world.BeginCooperativeSave(world.GetWorldFolderPath());Require(View(world).worker.outputs.leased==0,"operation join retires ready results only after all escaped families end");
    auto before_cancel=View(world);op.CancelBackgroundWorkers();Require(!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,before_cancel),"same-count direct worker cancellation changes the actual operation association");
    before_cancel=View(world);op.CancelBackgroundWorkers();Require(!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,before_cancel),"repeated actual worker cancellation cannot reuse an old packet");op.Cancel();

    // Foreign roots keep their credits; recovery occurs at a real producer.
    {
      UWorld a(nullptr,nullptr),b(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(a,root/"foreign-a");CooperativeTerrainHandoffSourceProbe::Configure(b,root/"foreign-b");
      a.BlockWorld.SetBlock(edit,8);b.BlockWorld.SetBlock(edit,9);Session foreign;foreign.BeginCreate(a,"unused",false);foreign.InitGenerationGrid(a,true);foreign.AdvanceParallelGeneration(a,4);CooperativeTerrainWorkerSourceProbe::Wait(foreign);
      auto old=foreign.ParallelGen->Completed.DrainAll();const std::weak_ptr<GenerationResultSourceOwner> old_root=foreign.WorkerSources;
      foreign.BeginSave(b,"unused");foreign.InitGenerationGrid(b,true);foreign.AdvanceParallelGeneration(b,1);
      Require(old.size()==8&&!foreign.Gen.GenChunkScheduleIndex&&!foreign.ReadTerrainWorkerSource(b).OutputColumnsUpper()&&foreign.WorkerSources->bank.Read().leased==8,"foreign live worker root stays unsupported and blocks successor admission");
      old.clear();foreign.AdvanceParallelGeneration(b,1);CooperativeTerrainWorkerSourceProbe::Wait(foreign);
      Require(old_root.expired()&&foreign.Gen.GenChunkScheduleIndex==2&&foreign.ReadTerrainWorkerSource(b).OutputColumnsUpper()==2&&a.BlockWorld.GetBlock(edit)==8&&b.BlockWorld.GetBlock(edit)==9,"actual last foreign retirement permits producer-side recovery without reinterpreting old data");foreign.Cancel();
    }

    auto previous=View(world);world.AdvanceStreamingFrameEpoch();Require(!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,previous),"actual next frame rejects an equal-count old packet");
    world.SetEnterSessionPhase(EnterSessionPhase::CooperativeLoad);previous=View(world);world.SetEnterSessionPhase(EnterSessionPhase::GpuWarmup);
    Require(!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,previous)&&View(world).entry_session,"full active-to-active entry phase is part of association");world.SetEnterSessionPhase(EnterSessionPhase::Done);
    previous=View(world);world.SetStreamingEnabled(false);Require(!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,previous),"streaming enable transition rejects old source");world.SetStreamingEnabled(true);
    previous=View(world);world.Streaming->GetStreamer()->SetEnabled(false);Require(!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,previous),"actual streamer pause flag is part of association");world.Streaming->GetStreamer()->SetEnabled(true);
    previous=View(world);world.AllowProceduralFill=false;Require(!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,previous),"actual producer fill flag is part of association");world.AllowProceduralFill=true;
    const auto saved_frame=world.StreamingFrameEpoch;world.StreamingFrameEpoch=INT_MAX;world.AdvanceStreamingFrameEpoch();Require(View(world).frame==uint64_t(INT_MAX)+1,"frame passes signed int boundary without narrowing");
    world.StreamingFrameEpoch=UINT64_MAX;world.AdvanceStreamingFrameEpoch();Require(world.StreamingFrameEpoch==UINT64_MAX&&!world.Streaming->ReadCooperativeTerrainHandoffSource(world).ColumnsUpper(),"actual exhausted frame saturates and cannot regain valid zero");world.StreamingFrameEpoch=saved_frame+2;
    const auto saved_stream_revision=world.Streaming->TerrainLifecycleRevision;world.Streaming->TerrainLifecycleRevision=UINT64_MAX;world.Streaming->NoteTerrainLifecycleTransition();
    Require(world.Streaming->TerrainLifecycleRevision==UINT64_MAX&&!world.Streaming->ReadCooperativeTerrainHandoffSource(world).ColumnsUpper(),"actual exhausted stream lifecycle cannot wrap");world.Streaming->TerrainLifecycleRevision=saved_stream_revision+1;
    op.TerrainLifecycleRevision=UINT64_MAX;op.CancelBackgroundWorkers();Require(!world.Streaming->ReadCooperativeTerrainHandoffSource(world).ColumnsUpper(),"actual exhausted operation association is unsupported");world.BeginCooperativeSave(world.GetWorldFolderPath());op.Cancel();

    // Ready generation and real disk IO participate in actual quiesce/abort.
    auto *scheduler=world.Streaming->GetChunkScheduler();const glm::ivec3 generated(-20,0,30),disk(-21,0,31);
    Require(scheduler&&scheduler->RequestLoad(generated,1,world.GetProceduralSettings()),"real lifecycle generation request");
    scheduler->Tick(world.BlockWorld,0,1);CooperativeTerrainHandoffSourceProbe::ReadyGeneration(*scheduler);
    CooperativeTerrainHandoffSourceProbe::Disk(world,disk);Require(world.Persistence->RequestAsyncTerrainColumnLoad(world,disk,6060)==TerrainColumnRead::Pending,"real lifecycle disk request");CooperativeTerrainHandoffSourceProbe::Ready(world);
    const auto ready=View(world);Require(ready.generation.ready==1&&ready.io.reads.io.admitted[0]==1,"actual ready generation and IO owners before quiesce");
    world.Streaming->QuiesceBackgroundWork(world,std::chrono::milliseconds(0));const auto paused=View(world);
    Require(!paused.streamer_enabled&&!paused.generation.retained&&!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,ready)&&world.BlockWorld.GetBlock(edit)==8,"actual synchronous quiesce retires accepted ready ownership and preserves edited data");
    previous=View(world);world.Persistence->AbortAsyncChunkIoFor(world,std::chrono::milliseconds(0));Require(!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,previous),"actual repeated IO abort changes lifecycle even at equal counts");
    UBackgroundQuiesceState background;previous=View(world);world.BeginBackgroundQuiesce(background);Require(!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,previous),"actual begin budgeted quiesce invalidates old association before first tick");
    int ticks=0;size_t quiesce_pools=0;while(!world.TickBackgroundQuiesce(background,std::chrono::milliseconds(0))&&++ticks<32)
      quiesce_pools=ReadyAllIo(world); // Observe every actual worker pool; only the next real Tick consumes ACKs and advances phases.
    if(!(ticks<32&&world.IsBackgroundQuiesceFinished()&&View(world).quiesce_finished&&world.BlockWorld.GetBlock(edit)==8))
      throw std::runtime_error("actual budgeted quiesce finishes within finite phase count with data intact "+Json{
        {"ticks",ticks},{"phase",int(background.phase)},{"drain_io_passes",background.drainIoPasses},
        {"wait_relight_passes",background.waitRelightPasses},{"wait_mesh_passes",background.waitMeshPasses},
        {"finished",world.IsBackgroundQuiesceFinished()},{"edited_block",world.BlockWorld.GetBlock(edit)}}.dump());
    previous=View(world);world.EnsureStreamingActiveAfterBackgroundQuiesce();Require(View(world).streamer_enabled&&!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,previous),"actual save-resume rebinds current enabled state");
    previous=View(world);Require(world.Streaming->TryRetireTerrainWorkForWorldReplace()&&!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,previous)&&world.BlockWorld.GetBlock(edit)==8,"actual replacement retirement keeps terrain while invalidating old producer association");
    View(world);world.EnsureStreamingActiveAfterBackgroundQuiesce();View(world);

    const auto active_attempts=Queries(world,true);
    UWorld empty(nullptr,nullptr);const auto empty_source=View(empty);Require(empty_source.inactive_empty&&empty_source.ColumnsUpper()==0,"actual producer-free inactive world has explicit known-empty source");const auto empty_attempts=Queries(empty,true);
    empty.BlockWorld.SetBlock({1,1,1},8);Require(!empty.Streaming->ReadCooperativeTerrainHandoffSource(empty).ColumnsUpper()&&!empty.Streaming->IsCooperativeTerrainHandoffSourceCurrent(empty,empty_source)&&empty.BlockWorld.GetBlock({1,1,1})==8,"nonstreaming edited world is unknown and preserved for N13");const auto unknown_attempts=Queries(empty,false);
    {
      UWorld bad(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(bad,root/"unknown");bad.BlockWorld.SetBlock(edit,8);bad.Streaming->GetStreamer()->SetRequiredDataDomain({0,0,0},0,false);
      bad.Streaming->GetStreamer()->SetCallbacks(nullptr,nullptr,nullptr,nullptr);bad.EnsureStreamingActiveAfterBackgroundQuiesce();
      Require(!bad.Streaming->ReadCooperativeTerrainHandoffSource(bad).ColumnsUpper()&&bad.BlockWorld.GetBlock(edit)==8,"actual resume cannot erase unknown prior callback ingress");Queries(bad,false);
    }
    CooperativeTerrainHandoffSource expired;std::weak_ptr<GenerationResultSourceOwner> retired_bank;std::vector<ChunkPopulateResult> retired_results;std::optional<UWorld> replaced;replaced.emplace(nullptr,nullptr);
    CooperativeTerrainHandoffSourceProbe::Configure(*replaced,root/"retiring");replaced->Streaming->GetStreamer()->SetRequiredDataDomain({0,0,0},0,false);replaced->BeginCooperativeCreate("unused",false);
    auto &retiring=*replaced->CoopSession;retiring.InitGenerationGrid(*replaced,true);retiring.AdvanceParallelGeneration(*replaced,4);CooperativeTerrainWorkerSourceProbe::Wait(retiring);retired_results=retiring.ParallelGen->Completed.DrainAll();retired_bank=retiring.WorkerSources;expired=View(*replaced);const auto *old_address=&*replaced;replaced.reset();
    Require(retired_results.size()==8&&!retired_bank.expired()&&expired.clock.expired()&&!expired.Complete(),"world expiry cannot qualify a packet even while eight actual escaped families remain physically owned");
    replaced.emplace(nullptr,nullptr);Require(&*replaced==old_address&&View(*replaced).ColumnsUpper()==0&&!replaced->Streaming->IsCooperativeTerrainHandoffSourceCurrent(*replaced,expired),"actual same-address replacement has its own known-empty association");retired_results.clear();Require(retired_bank.expired(),"last actual escaped owner retires old world bank after replacement");replaced.reset();
    previous=View(world);CooperativeTerrainInputSourceProbe::Configure(world);
    Require(!world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,previous)&&!world.Streaming->ReadCooperativeTerrainHandoffSource(world).ColumnsUpper()&&world.BlockWorld.GetBlock(edit)==8,"registry replacement rejects old lifetime and unmatched held streamer registry without changing data");
    return {{"schema","cooperative-terrain-lifecycle-k06.v1"},{"status","PASS_FOCUSED_K06_REQUIRES_AFFECTED_CONSUMERS_AND_COMMITTED_WITNESS"},{"boundary_checks",boundary},{"boundary_data_preserved",true},
      {"cases",{{"L1",true},{"L2",true},{"L3",true},{"L4",true},{"L5",true},{"L6",true}}},{"physical_limit",8},{"operation_reset_kinds",reset_cases},{"operation_refusal_preserved_bank",refused},
      {"same_bank_across_operations",true},{"foreign_root_recovery",true},{"all_frame_entry_pause_flags",true},{"saturating_exhaustion_controls",true},{"budgeted_quiesce_ticks",ticks},
      {"quiesce_worker_pools",quiesce_pools},{"dedicated_flags_pool_observed",true},
      {"expired_world_escaped_families",8},{"registry_replacement_rejected",true},{"active_query_count",8},{"inactive_query_count",8},{"unknown_query_count",8},
      {"active_query_requests",active_attempts},{"inactive_query_requests",empty_attempts},{"unknown_query_requests",unknown_attempts},{"session_inline_bytes",sizeof(Session)},
      {"new_per_column_fields",0},{"N12_complete",false},{"whole_N_qualified",false}};
  }
};
}
