#pragma once
#include "Test/WorldStorageLayout.h"
#include "Test/TerrainUnionFixture.h"
#include "Test/TerrainCreatorSourceLayoutFixture.h"

namespace cutum
{
inline nlohmann::json CooperativeTerrainInputSourceProbe::RunTerrainUnionProtocol(const std::filesystem::path &report)
{
  Json out={{"status","FAIL"},{"cases",Json::array()},{"C08_complete",false}};
  const auto pass=[&](const char *id,Json detail){out["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
  TerrainPublicEditContext context;
  try
  {
    context.Init();Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"actual protocol source content");
    const auto root=std::filesystem::path(report.string()+".data");Require(std::filesystem::create_directories(root),"fresh protocol fixture");
    UWorld world(nullptr,nullptr),foreign(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(world,root/"main");CooperativeTerrainHandoffSourceProbe::Configure(foreign,root/"foreign");
    Require(!world.Streaming->ReadTerrainAdmittedUnionSource(world).ColumnsUpper(),"unpublished real ingress domain is unknown");
    world.Streaming->GetStreamer()->SetRequiredDataDomain({0,0,0},0,false);foreign.Streaming->GetStreamer()->SetRequiredDataDomain({0,0,0},0,false);
    const auto current=[&]{const auto s=world.Streaming->ReadTerrainAdmittedUnionSource(world);if(!s.ColumnsUpper()||!world.Streaming->IsTerrainAdmittedUnionSourceCurrent(world,s)){
      auto raw=s;raw.bound=true;raw.covered=63;throw std::runtime_error("actual complete production terrain source "+Json{{"bound",s.bound},{"covered",s.covered},{"handoff",s.handoff.Complete()},{"handoff_upper",s.handoff.ColumnsUpper().value_or(UINT64_MAX)},{"io",s.handoff.io.Complete()},{"callbacks",s.handoff.callbacks_known},{"retained",s.retained.ColumnsUpper().value_or(UINT64_MAX)},{"generation",s.handoff.generation_enabled},{"scheduler",s.scheduler.ColumnsUpper().value_or(UINT64_MAX)},{"scheduler_known",s.scheduler.known},{"raw_components",raw.Components().has_value()},{"handoff_current",world.Streaming->IsCooperativeTerrainHandoffSourceCurrent(world,s.handoff)}}.dump());}return s;};
    const auto initial=current();size_t rejected=0;
    const auto reject=[&](const TerrainAdmittedUnionSource &s){Require(!world.Streaming->IsTerrainAdmittedUnionSourceCurrent(world,s),"altered or stale packet rejected");++rejected;};
    auto bad=initial;bad.covered&=~1u;Require(!bad.ColumnsUpper(),"missing required component is not zero");reject(bad);
    bad=initial;bad.bound=false;Require(!bad.ColumnsUpper(),"unbound packet is not zero");reject(bad);
    bad=initial;bad.retained.upper=UINT64_MAX;Require(!bad.ColumnsUpper(),"missing retained producer input is not zero");reject(bad);
    bad=initial;++bad.retained.upper;reject(bad);
    bad=initial;bad.retained.creation.clock=foreign.BlockWorld.GetChunkManager().GetInputRevisionIdentity();Require(!bad.ColumnsUpper(),"foreign manager clock refuses association");reject(bad);
    bad=initial;bad.handoff.world=&foreign;Require(!bad.ColumnsUpper(),"foreign world refuses association");reject(bad);
    bad=initial;++bad.handoff.frame;reject(bad);
    bad=initial;bad.scheduler.owner=nullptr;Require(!bad.ColumnsUpper(),"missing actual scheduler source is not zero");reject(bad);
    bad=initial;bad.handoff.admission.overflow=true;Require(!bad.ColumnsUpper(),"admission component overflow refuses");reject(bad);
    bad=initial;bad.retained.upper=UINT64_MAX-1;Require(!bad.ColumnsUpper(),"whole checked sum refuses sentinel overflow");reject(bad);
    Require(!world.Streaming->IsTerrainAdmittedUnionSourceCurrent(foreign,initial)&&!foreign.Streaming->IsTerrainAdmittedUnionSourceCurrent(world,initial),"foreign actual service/world refuses");
    Require(!foreign.Streaming->ReadTerrainAdmittedUnionSource(world).ColumnsUpper(),"foreign service getter refuses before peer source evaluation");
    pass("P01",{{"altered_packet_controls",rejected},{"foreign_services",true},{"missing_and_overflow_not_zero",true}});

    bool passive=true;size_t allocations;const auto clock=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto refs=clock.use_count();
    {observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=world.Streaming->ReadTerrainAdmittedUnionSource(world);passive&=s.ColumnsUpper()==initial.ColumnsUpper()&&world.Streaming->IsTerrainAdmittedUnionSourceCurrent(world,s)&&clock.use_count()==refs;}allocations=observation::Snapshot().attempts;}
    Require(passive&&!allocations&&!world.BlockWorld.HasAnyNonAir(),"passive source/currentness queries allocate0,preserve original clock and world");
    world.AdvanceStreamingFrameEpoch();reject(initial);const auto frame=current();const glm::ivec3 cell(-1009,1,1601);
    Require(world.AddObject("stone",BlockCenter(cell)),"actual public terrain mutation");reject(frame);const auto written=current();Require(written.retained.ColumnsUpper()==1&&world.BlockWorld.GetBlock(cell)==8,"actual retained prewrite source remains producer-qualified");
    size_t vertical_queries=0;bool vertical_known=true;auto &manager=world.BlockWorld.GetChunkManager();
    manager.SetBeforeChunkAllocationFn([&]{size_t attempts;{observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=world.Streaming->ReadTerrainAdmittedUnionSource(world);vertical_known&=s.ColumnsUpper().has_value()&&s.retained.ColumnsUpper()==1&&world.Streaming->IsTerrainAdmittedUnionSourceCurrent(world,s);++vertical_queries;}attempts=observation::Snapshot().attempts;}vertical_known&=!attempts;});
    manager.EnsureChunk({FloorDiv(cell.x,CHUNK_SIZE),1,FloorDiv(cell.z,CHUNK_SIZE)});manager.SetBeforeChunkAllocationFn({});
    Require(vertical_known&&vertical_queries==8&&current().retained.ColumnsUpper()==1,"unscoped new Y in existing XZ has no extra horizontal input");
    world.BlockWorld.SetBlock(cell+glm::ivec3(0,1,0),8);Require(current().retained.ColumnsUpper()==1,"loaded-only same-column write retains known numeric source");
    world.BlockWorld.Clear();reject(written);Require(current().retained.ColumnsUpper()==0,"actual clear retires creation interval");
    world.BeginCooperativeCreate("unused-protocol-direct",false);auto &op=*world.CoopSession;op.InitGenerationGrid(world,true);const auto direct=current();
    bad=direct;bad.grid.known=false;Require(!bad.ColumnsUpper(),"missing grid is not zero");reject(bad);
    bad=direct;++bad.grid.manager_revision;Require(!bad.ColumnsUpper(),"mixed manager revisions refuse");reject(bad);
    bad=direct;++bad.grid.frame;Require(!bad.ColumnsUpper(),"mixed frame refuses");reject(bad);
    bad=direct;++bad.grid.epoch;Require(!bad.ColumnsUpper(),"mixed operation refuses");reject(bad);
    op.BeginCreate(world,"unused-protocol-new-operation",false);reject(direct);Require(current().grid.InputColumnsUpper()==0,"new actual operation with no generation rows is explicit0");
    pass("P02",{{"passive_queries",8},{"query_allocations",allocations},{"vertical_preallocation_queries",vertical_queries},{"vertical_query_allocations",0},{"loaded_only_supported",true},{"actual_frame_mutation_clear_operation",true},{"grid_association_controls",4}});

    auto settings=world.GetProceduralSettings();settings.AsyncChunkGeneration=true;world.SetProceduralSettings(settings);op.InitGenerationGrid(world,true);op.AdvanceParallelGeneration(world,1);CooperativeTerrainWorkerSourceProbe::Wait(op);
    size_t install_queries=0,install_witnesses=0;bool install_known=true;
    manager.SetBeforeChunkAllocationFn([&]{++install_witnesses;size_t attempts;{observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=world.Streaming->ReadTerrainAdmittedUnionSource(world);install_known&=s.ColumnsUpper().has_value()&&world.Streaming->IsTerrainAdmittedUnionSourceCurrent(world,s);++install_queries;}attempts=observation::Snapshot().attempts;}install_known&=!attempts;});
    op.AdvanceParallelGeneration(world,1);CooperativeTerrainWorkerSourceProbe::Wait(op);manager.SetBeforeChunkAllocationFn({});
    Require(install_known&&install_witnesses>0&&install_queries==8*install_witnesses&&manager.GetResidentTerrainColumnCount()==2,"actual cooperative worker world install has a preallocation union");
    auto escaped=op.ParallelGen->Completed.DrainAll();Require(escaped.size()==2,"actual returned physical result families");const auto ready=current();
    Require(ready.cooperative.ColumnsUpper()==2,"actual retained finalized outputs counted");
    op.BeginCreate(world,"unused-protocol-retired-pool",false);Require(!op.ParallelGen,"old actual pool and populator retired");reject(ready);const auto retired=current();
    Require(retired.cooperative.ColumnsUpper()==2&&retired.grid.InputColumnsUpper()==0&&retired.handoff.worker.outputs.leased==2,"same original bank retains escaped results without old populator");
    const auto strong=op.WorkerSources.use_count();bool retired_passive=true;size_t retired_allocations;
    {observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=world.Streaming->ReadTerrainAdmittedUnionSource(world);retired_passive&=s.cooperative.ColumnsUpper()==2&&world.Streaming->IsTerrainAdmittedUnionSourceCurrent(world,s)&&op.WorkerSources.use_count()==strong;}retired_allocations=observation::Snapshot().attempts;}
    Require(retired_passive&&!retired_allocations,"retired pool snapshots allocate0 and preserve physical owner");
    bad=retired;bad.cooperative.owner=nullptr;Require(!bad.ColumnsUpper(),"missing retained physical source is not zero");reject(bad);
    bad=retired;bad.cooperative.environment.registry=foreign.BlockRegistry->GetLifetimeIdentity();Require(!bad.ColumnsUpper(),"foreign physical registry environment refuses");reject(bad);
    bad=retired;++bad.cooperative.revision;Require(!bad.ColumnsUpper(),"mixed actual bank revision refuses");reject(bad);
    bad=retired;++bad.cooperative.columns;reject(bad);
    auto loan=GenerationColumnSourceLease::TryCreate(op.WorkerSources,true);Require(bool(loan),"real unused physical slot reserved");
    Require(!world.Streaming->ReadTerrainAdmittedUnionSource(world).ColumnsUpper()&&op.WorkerSources->bank.Read().leased==3,"Preparing without actual published plan refuses,work retained");
    op.WorkerSources->bank.ReturnedNoStorage(loan->ticket);Require(current().cooperative.ColumnsUpper()==2,"actual explicit empty finalization restores finite source");loan.reset();
    escaped.clear();Require(current().cooperative.ColumnsUpper()==0&&op.WorkerSources->bank.Read().leased==0,"only last actual owners retire retained outputs");
    pass("P03",{{"worker_install_queries",install_queries},{"worker_install_witnesses",install_witnesses},{"retired_pool_actual_outputs",2},{"retired_passive_queries",8},{"query_allocations",retired_allocations},{"owners_preserved",true},{"missing_plan_not_zero",true},{"explicit_empty_restores",true},{"last_owner_retires",true}});

    {
      UWorld sync(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(sync,root/"sync");const glm::ivec3 ground(-31,0,41);auto &stream=*sync.Streaming->GetStreamer();stream.SetRequiredDataDomain(ground,0,true);
      auto &m=sync.BlockWorld.GetChunkManager();size_t witnesses=0,queries=0;bool known=true;
      m.SetBeforeChunkAllocationFn([&]{++witnesses;size_t attempts;{observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=sync.Streaming->ReadTerrainAdmittedUnionSource(sync);known&=s.ColumnsUpper().has_value()&&sync.Streaming->IsTerrainAdmittedUnionSourceCurrent(sync,s);++queries;}attempts=observation::Snapshot().attempts;}known&=!attempts;});
      UFrameDeadline::Get().BeginFrame(0);stream.EnsureDataColumns({ground},1);m.SetBeforeChunkAllocationFn({});
      Require(known&&witnesses>0&&queries==8*witnesses&&sync.BlockWorld.GetBlock(ground*CHUNK_SIZE+glm::ivec3(0,3,0))==9,"actual default synchronous generation has a preallocation union");
      pass("P04_SYNC",{{"cold_witnesses",witnesses},{"passive_queries",queries},{"query_allocations",0}});
    }
    Json repair=Json::array();
    for(int refusal=0;refusal<2;++refusal)
    {
      UWorld save(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(save,root/("save-"+std::to_string(refusal)));const glm::ivec3 ground(-7,0,5),edit(2001,3,-2001);save.Streaming->GetStreamer()->SetRequiredDataDomain(ground,0,true);
      UChunk frame(ground);frame.SetBlockLocal({1,1,1},8);Require(save.GetChunkStorage().SaveChunk(ground,frame,save.GetWorldFolderPath(),*save.BlockRegistry),"actual saved repair input");Require(save.AddObject("stone",BlockCenter(edit)),"actual independent admitted save edit");
      auto &m=save.BlockWorld.GetChunkManager();m.MarkTerrainColumnReadUnresolved(ground);save.BeginCooperativeSave(save.GetWorldFolderPath(),false);auto &saving=*save.CoopSession;size_t queries=0;bool known=true;std::optional<observation::Scope> recovery;
      m.SetBeforeChunkAllocationFn([&]{size_t attempts;{observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=save.Streaming->ReadTerrainAdmittedUnionSource(save);known&=s.ColumnsUpper().has_value()&&save.Streaming->IsTerrainAdmittedUnionSourceCurrent(save,s);++queries;}attempts=observation::Snapshot().attempts;}known&=!attempts;if(refusal){recovery.emplace(0);throw std::bad_alloc{};}});
      UNullProgressSink sink;const bool done=saving.Tick(save,sink,1);const auto recovery_attempts=observation::Snapshot().attempts;recovery.reset();m.SetBeforeChunkAllocationFn({});
      Require(known&&queries==8&&!done&&!saving.Failed&&save.BlockWorld.GetBlock(edit)==8,"actual Save repair remains active silently with preallocation bound");
      if(refusal){Require(m.HasUnresolvedTerrainColumnRead(ground),"refused repair input retained");saving.Tick(save,sink,1);}
      Require(!saving.Failed&&!m.HasUnresolvedTerrainColumnRead(ground)&&save.BlockWorld.GetBlock(ground*CHUNK_SIZE+glm::ivec3(1))==8&&save.BlockWorld.GetBlock(edit)==8,"actual Save retry repairs original column and preserves edit");
      repair.push_back({{"refusal",bool(refusal)},{"passive_queries",queries},{"query_allocations",0},{"ordinary_recovery_allocations",refusal?recovery_attempts:0},{"silent_automatic_retry",true},{"original_data_preserved",true}});saving.Cancel();
    }
    pass("P04_SAVE",repair);

    TerrainAdmittedUnionSource expired;{UWorld temporary(nullptr,nullptr);CooperativeTerrainHandoffSourceProbe::Configure(temporary,root/"temporary");temporary.Streaming->GetStreamer()->SetRequiredDataDomain({0,0,0},0,false);expired=temporary.Streaming->ReadTerrainAdmittedUnionSource(temporary);Require(expired.ColumnsUpper().has_value(),"actual temporary source");}
    Require(expired.handoff.clock.expired()&&!expired.ColumnsUpper(),"borrowed source retains no retired manager");
    UWorld empty(nullptr,nullptr);const auto inactive=empty.Streaming->ReadTerrainAdmittedUnionSource(empty);Require(inactive.ColumnsUpper()==0&&empty.Streaming->IsTerrainAdmittedUnionSourceCurrent(empty,inactive),"explicit actual inactive empty0");empty.Streaming.reset();
    Require(!empty.Streaming,"missing service has no source");world.BlockWorld.SetBlock({160001,1,160001},8);
    Require(world.BlockWorld.GetBlock({160001,1,160001})==8&&!world.Streaming->ReadTerrainAdmittedUnionSource(world).ColumnsUpper(),"raw cold data preserved with qualification refusal");
    pass("P04",{{"expired_manager",true},{"inactive_empty",true},{"missing_service",true},{"raw_cold_preserved_unknown",true}});
    const auto layout=ReadTerrainCreatorSourceLayout();Require(layout["manager_bytes"]==(1064+64)&&layout["block_world_bytes"]==test::world_layout::BlockWorld&&layout["world_bytes"]==test::world_layout::World&&layout["record_payload_bytes"]==240&&sizeof(Session)==test::world_layout::CooperativeSession,"exact Release world, record and session layouts");
    out["layout"]={{"union_source_bytes",sizeof(TerrainAdmittedUnionSource)},{"worker_admitted_summary_bytes",sizeof(GenerationColumnSourceBank::AdmittedSummary)},{"session_bytes",sizeof(Session)},{"owned_layout",layout},{"new_owned_fields",0},{"new_heap_owners",0}};
    pass("P05",out["layout"]);out["status"]="PASS_PRODUCTION_TERRAIN_UNION_PACKET_LIFECYCLE_AND_PRICE";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
