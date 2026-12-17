#pragma once
#include "Test/CooperativeTerrainBoundsSourceFixture.h"
#include "Core/Memory/StlSourceStorage.h"

namespace cutum
{
struct CooperativeTerrainInputSourceProbe
{
  using Json=nlohmann::json;
  using Session=UWorldCooperativeSession;
  static Json RunUnscheduledGrid(const std::filesystem::path &report);
  static Json RunGridTextKeys(const std::filesystem::path &report,bool baseline=false);
  static Json RunGridConfiguration(const std::filesystem::path &report,bool baseline=false);
  using TerrainUnionObserver=std::function<std::optional<uint64_t>(UWorld&)>;
  static std::optional<std::array<uint64_t,6>> ReadTerrainUnionCandidate(UWorld &world) noexcept;
  static Json RunTerrainUnion(const std::filesystem::path &report,const TerrainUnionObserver &observe={});
  static Json RunTerrainUnionProtocol(const std::filesystem::path &report);
  static Json RunFiveSourceJoin(const std::filesystem::path &report);
  static Json RunCreatorDiskBaseline(const std::filesystem::path &report,bool json=false,size_t failure_at=1);
  static Json RunCreatorDiskRecovery(const std::filesystem::path &report);
  static Json RunCreatorDiskContexts(const std::filesystem::path &report);
  static Json RunCreatorPhysicsClosure(const std::filesystem::path &report);
  static void Require(bool okay,const char *message){if(!okay)throw std::runtime_error(message);}
  static void Configure(UWorld &world)
  {
    auto defs=std::make_shared<UBlockDefinitionStorage>();BlockDefinition bedrock,stone,grass;
    bedrock.Name="bedrock";stone.Name="stone";grass.Name="grass";
    bedrock.Physics=stone.Physics=grass.Physics=BlockPhysicsProfile::Solid();
    defs->ReplaceAll({{7,bedrock},{8,stone},{9,grass}},{{"bedrock",7},{"stone",8},{"grass",9}});
    world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,defs);world.BlockWorld.SetFluidDefinitions(defs.get());
    ProceduralSettings s;s.Generator=ProceduralGenerator::Flat;s.MinHeight=0;s.MaxHeight=15;s.FlatSurfaceY=3;
    s.FillWater=false;s.AsyncChunkGeneration=false;s.AsyncChunkIo=false;s.AsyncRelight=false;world.SetProceduralSettings(s);
    world.SetRenderDistanceChunks(1);world.PhysicsFlags.EnableCollisionReadinessGate=false;
    world.SetSpawnPoint({-1.f,3.f,-17.f});world.SetLightingRelightDeferred(true);
  }
  static CooperativeTerrainInputSource View(Session &op,const UWorld &world,uint64_t upper)
  {
    const auto source=op.ReadTerrainInputSource(world);
    Require(source.InputColumnsUpper()==upper&&op.IsTerrainInputSourceCurrent(world,source),"actual same-call cooperative input source");return source;
  }
  static Json Run(const std::filesystem::path &report)
  {
    UWorld world(nullptr,nullptr);Configure(world);const glm::ivec3 first(1,1,1),second(33,1,1),third(65,1,1);
    world.BlockWorld.SetBlock(first,8);world.BlockWorld.SetBlock(second,8);
    Session boundary_op;boundary_op.BeginSave(world,"unused-input-source");const auto bs=boundary_op.ReadTerrainInputSource(world);
    const bool boundary_data=world.BlockWorld.GetBlock(first)==8&&world.BlockWorld.GetBlock(second)==8;
    const std::array<bool,3> boundary{boundary_op.Input.PredecessorColumns==2,
      boundary_data&&world.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount()==2,
      bs.InputColumnsUpper()==2&&boundary_op.IsTerrainInputSourceCurrent(world,bs)};
    if(boundary!=std::array<bool,3>{true,true,true})return {{"schema","cooperative-terrain-input-k02.v1"},{"status","FAIL"},
      {"boundary_checks",boundary},{"boundary_data_preserved",boundary_data},{"exception","actual cooperative predecessor input source boundary"},{"N12_complete",false}};

    Session op;View(op,world,0);op.Active=true;Require(!op.ReadTerrainInputSource(world).Complete(),"manually active fresh session is unsupported");op.Active=false;
    op.BeginSave(world,"unused-input-source");const auto saved=View(op,world,2);
    world.BlockWorld.SetBlock(third,9);Require(View(op,world,2).predecessor_columns==2,"later residency does not rewrite operation predecessor");
    op.BeginCreate(world,"input-source-no-create",false);const auto created=View(op,world,3);
    Require(created.epoch!=saved.epoch&&!op.IsTerrainInputSourceCurrent(world,saved),"new actual operation replaces epoch and captures current N0");
    world.BlockWorld.Clear();Require(View(op,world,3).predecessor_columns==3,"captured predecessor survives actual manager clear");
    op.BeginSave(world,"unused-input-source");Require(View(op,world,0).predecessor_columns==0,"known zero predecessor after new Begin");
    world.BlockWorld.SetBlock(first,8);world.BeginCooperativeLoad("unused-input-source");
    Require(world.CoopSession&&world.CoopSession->Input.PredecessorColumns==1&&!world.CoopSession->ReadTerrainInputSource(world).Complete(),"actual world-owned load factory captures N0 before Init");
    world.CancelCooperativeOperation();world.BlockWorld.Clear();

    const auto root=std::filesystem::path(report.string()+".data-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Require(std::filesystem::create_directories(root),"fresh owned input-source fixture");world.SetWorldFolderPath(root.string());TerrainIoInstallSourceProbe::Wait(world);
    UNullProgressSink sink;world.BlockWorld.SetBlock(first,8);Session init_op;init_op.BeginLoad(world,root.string());
    init_op.HandlePhaseInit(world,sink,1);TerrainIoInstallSourceProbe::Wait(world);
    Require(init_op.Input.PredecessorColumns==1&&!world.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount(),"actual load Init clears terrain after capturing predecessor");init_op.Cancel();
    UBlockWorld input;const glm::ivec3 inside(-1,0,-2),outside(8,0,-7),edit(4,15,5);
    input.SetBlock(inside*CHUNK_SIZE+edit,9);input.SetBlock(outside*CHUNK_SIZE+edit,8);auto &storage=world.GetChunkStorage();
    for(auto coord:{inside,outside})Require(storage.SaveChunk(coord,*input.GetChunkManager().GetChunk(coord),root.string(),*world.BlockRegistry),"write owned real legacy input frames");
    storage.SetWriteFormat(ChunkWriteFormat::Json);Require(storage.SaveChunk(inside,*input.GetChunkManager().GetChunk(inside),root.string(),*world.BlockRegistry),"alternate real format duplicate XZ");storage.SetWriteFormat(ChunkWriteFormat::Binary);
    std::ofstream(root/"chunks"/"ignored.txt")<<"owned input fixture";
    world.BlockWorld.SetBlock(first,8);op.BeginLoad(world,root.string());
    Require(!op.ReadTerrainInputSource(world).Complete(),"load remains unknown before actual input plans");
    op.ChunkScanCursor=std::filesystem::directory_iterator(root/"chunks");int batches=0,unknown_batches=0;bool done=false;
    while(!done&&batches++<8){done=op.ScanChunkFilesBatch(0);if(!done){Require(!op.ReadTerrainInputSource(world).Complete()&&!op.Input.LegacyKnown,"partial actual scan is unknown");++unknown_batches;}}
    Require(done&&batches==4&&unknown_batches==3&&op.CompletedChunkFileCount==3&&!op.Input.SpatialKnown,"same-call scan seals3 paths but not future spatial decision");
    std::sort(op.ChunkFiles.begin(),op.ChunkFiles.end());op.HandlePhaseLoadChunks(world,sink,1);
    const auto partial=View(op,world,4);Require(partial.candidate_paths==3&&partial.candidate_index==1,"partial actual consumer retains sealed input");
    op.HandlePhaseLoadChunks(world,sink,8);const auto retired=View(op,world,4);
    Require(!op.IsTerrainInputSourceCurrent(world,partial)&&retired.legacy_candidates==3&&!retired.candidate_paths&&op.ChunkFiles.capacity()==0&&
      world.BlockWorld.GetBlock(inside*CHUNK_SIZE+edit)==9&&world.BlockWorld.GetBlock(outside*CHUNK_SIZE+edit)==8,"retired paths preserve captured input and actual saved edits");

    world.BlockWorld.Clear();world.BlockWorld.SetBlock(first,8);op.BeginLoad(world,root.string());op.Spatial.SpatialStreamingLoad=true;
    op.Spatial.SpatialCenter=inside;op.Spatial.SpatialRadius=2;Require(op.ScanChunkFilesBatch(0),"actual spatial branch has no legacy scan");
    op.HandlePhaseLoadChunks(world,sink,1);const auto spatial=View(op,world,26);
    Require(spatial.predecessor_columns==1&&spatial.spatial.CheckedCount()==25&&spatial.spatial_rows==25&&!spatial.spatial_index,"actual spatial builder seals25 signed columns before reads");
    op.HandlePhaseSpatialChunks(world,sink,1);const auto visited=View(op,world,26);
    Require(visited.spatial_index==1&&visited.spatial_visited==1&&!op.IsTerrainInputSourceCurrent(world,spatial)&&world.BlockWorld.GetBlock(inside*CHUNK_SIZE+edit)==9,"actual spatial read consumes owned in-range saved value");
    // Observe actual asynchronous plan rows without a scheduling race.
    const glm::ivec3 async_column=inside+glm::ivec3(-1,0,-1);input.SetBlock(async_column*CHUNK_SIZE+edit,8);
    Require(storage.SaveChunk(async_column,*input.GetChunkManager().GetChunk(async_column),root.string(),*world.BlockRegistry),"actual next spatial queue input frame");
    world.ProceduralTemplate.AsyncChunkIo=true;CooperativeTerrainInputSource async;
    {TerrainReadAdmissionSourceProbe::Gate gate;TerrainReadAdmissionSourceProbe::Resume resume{gate};TerrainIoInstallSourceProbe::Park(world,gate);
      op.HandlePhaseSpatialChunks(world,sink,1);async=View(op,world,26);
      Require(async.spatial_index==2&&async.spatial_async_rows==1,"actual parked async plan input row stays inside sealed spatial envelope");}
    TerrainIoInstallSourceProbe::Wait(world);world.Persistence->TickAsyncChunkIo(world,10,1000.0);world.ProceduralTemplate.AsyncChunkIo=false;
    op.Cancel();const auto cancelled_spatial=View(op,world,26);
    Require(!cancelled_spatial.active&&!op.IsTerrainInputSourceCurrent(world,async)&&cancelled_spatial.spatial.CheckedCount()==25,"cancel retains already accepted spatial envelope");
    op.BeginLoad(world,root.string());op.ChunkScanCursor=std::filesystem::directory_iterator(root/"chunks");
    Require(!op.ScanChunkFilesBatch(0),"cancel case starts a real partial scan");const auto encountered=op.ChunkFiles.size(),cancel_n0=op.Input.PredecessorColumns;
    op.Cancel();const auto cancelled=View(op,world,cancel_n0+encountered);
    Require(cancelled.legacy_candidates==encountered&&!cancelled.candidate_paths&&op.ChunkScanCursor==std::filesystem::directory_iterator{},"cancel seals only encountered candidates and retires future disk ingress");
    const auto old_epoch=cancelled.epoch;for(int i=0;i<8;++i){op.BeginSave(world,"unused-input-source");Require(op.Input.Epoch!=old_epoch,"repeat Begin has unique operation epoch");}
    Require(!op.IsTerrainInputSourceCurrent(world,cancelled),"new operation invalidates prior cancelled input view");

    size_t invalid_plans=0;
    for(const auto plan:std::array<std::pair<glm::ivec3,int>,4>{{{{0,0,0},-1},{{0,0,0},INT_MAX},{{INT_MAX,0,0},1},{{0,0,INT_MIN},1}}})
    {
      op.BeginLoad(world,root.string());op.Spatial.SpatialStreamingLoad=true;op.Spatial.SpatialCenter=plan.first;op.Spatial.SpatialRadius=plan.second;
      world.HasPersistedSave=true;Require(op.ScanChunkFilesBatch(0),"empty actual legacy branch before invalid spatial plan");bool refused=false;
      const auto retained_capacity=op.Spatial.SpatialColumnQueue.capacity();
      try{op.HandlePhaseLoadChunks(world,sink,1);}catch(const std::length_error &){refused=true;}
      Require(refused&&op.Spatial.SpatialColumnQueue.empty()&&op.Spatial.SpatialColumnQueue.capacity()==retained_capacity&&!op.ReadTerrainInputSource(world).Complete(),"invalid spatial plan rejects before queue allocation/arithmetic");++invalid_plans;
    }
    world.HasPersistedSave=false;op.BeginSave(world,"unused-input-source");const auto base=View(op,world,world.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount());
    auto missing=base;missing.covered&=~1u;auto zero=base;zero.epoch=0;auto overflow=base;overflow.predecessor_columns=UINT64_MAX;overflow.legacy_candidates=1;
    auto forged=base;++forged.predecessor_columns;
    Require(!missing.Complete()&&!zero.Complete()&&!overflow.InputColumnsUpper()&&!op.IsTerrainInputSourceCurrent(world,forged),"missing zero overflow and forged input facts reject");
    UWorld other(nullptr,nullptr);Session other_op;Require(!op.IsTerrainInputSourceCurrent(other,base)&&!other_op.IsTerrainInputSourceCurrent(world,base),"foreign world and session reject");
    op.CurrentPhase=Session::Phase::Done;op.Tick(other,sink,1);
    Require(!op.ReadTerrainInputSource(world).Complete(),"actual foreign Tick sticky provenance invalidation");
    op.BeginSave(world,"unused-input-source");View(op,world,base.predecessor_columns);
    CooperativeTerrainInputSource expired;Session detached;
    {UWorld ephemeral(nullptr,nullptr);detached.BeginSave(ephemeral,"unused-input-source");expired=View(detached,ephemeral,0);}
    Require(expired.clock.expired()&&!expired.Complete()&&!detached.ReadTerrainInputSource(world).Complete(),"retired manager weak identity and address reuse cannot qualify");

    const auto identity=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto strong=identity.use_count();
    const auto index=op.ChunkFileIndex;const auto pool=op.GetGenerationPoolDomain();size_t query_attempts=SIZE_MAX;bool query_okay=true;
    {
      observation::Scope refuse(0);for(int i=0;i<8;++i){const auto s=op.ReadTerrainInputSource(world);query_okay&=s.Complete()&&op.IsTerrainInputSourceCurrent(world,s)&&s.InputColumnsUpper()==base.predecessor_columns;}
      query_attempts=observation::Snapshot().attempts;
    }
    Require(query_okay&&!query_attempts&&identity.use_count()==strong&&op.ChunkFileIndex==index&&op.ChunkScanCursor==std::filesystem::directory_iterator{}&&
      op.GetGenerationPoolDomain().identity==pool.identity,"eight input queries allocate0 and preserve strong counts/progress/generator");
    size_t factory_bytes=0,factory_model=0;
    {
      observation::Scope measured;{auto fresh=std::make_unique<Session>();StlSourceStorage source;source.Hash(fresh->Save.WrittenColumns);
        factory_model=sizeof(Session)+source.bytes.requested;factory_bytes=observation::Snapshot().live;
        Require(source.bytes.supported&&factory_model==factory_bytes,"actual session factory sizeof and existing hash backing exactly cover fixed metadata");}
      Require(!observation::Snapshot().live&&!observation::Snapshot().blocks,"factory metadata retires without key history");
    }
    op.Cancel();boundary_op.Cancel();detached.Cancel();
    return {{"schema","cooperative-terrain-input-k02.v1"},{"status","PASS_SCOPED_N12_I_K02_INPUT_PREDECESSOR_SOURCE"},{"boundary_checks",boundary},{"boundary_data_preserved",boundary_data},
      {"cases",{{"B1",true},{"B2",true},{"B3",true},{"B4",true},{"B5",true},{"B6",true},{"B7_positive_boundary",true}}},
      {"scan_batches",batches},{"unknown_scan_batches",unknown_batches},{"legacy_candidates",3},{"legacy_prefix_upper",4},{"candidate_paths_retired",true},
      {"spatial_columns",25},{"spatial_prefix_upper",26},{"spatial_reads",visited.spatial_index},{"async_plan_rows",async.spatial_async_rows},{"invalid_spatial_plans",invalid_plans},
      {"cancel_encountered_candidates",encountered},{"actual_saved_edits_preserved",true},{"source_query_count",8},{"source_query_requests",query_attempts},
      {"factory_bytes",factory_bytes},{"factory_model",factory_model},{"fixed_input_metadata_bytes",sizeof(Session::FInputState)},{"new_per_column_fields",0},
      {"output_source_qualified",false},{"N12_complete",false},{"whole_N_qualified",false}};
  }
};
}
