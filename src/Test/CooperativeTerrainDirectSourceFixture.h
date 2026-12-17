#pragma once
#include "Test/CooperativeTerrainInputSourceFixture.h"
#include "WorldGen/Features/ObjectFeaturePlacer.h"

namespace cutum
{
struct CooperativeTerrainDirectSourceProbe
{
  using Json=nlohmann::json;using Session=UWorldCooperativeSession;using Rect=TerrainColumnRectangle;
  static Json RunCreatorDirectBaseline(const std::filesystem::path &report);
  static Json RunCreatorDirect(const std::filesystem::path &report);
  static void Require(bool okay,const char *message){if(!okay)throw std::runtime_error(message);}
  static WorldGenContext Context(UBlockWorld &world,UBlockRegistry &registry,const ProceduralSettings &settings)
  {WorldGenContext ctx(world,registry,settings);ctx.ResolveBlockIds();return ctx;}
  static CooperativeTerrainDirectSource View(Session &op,const UWorld &world,uint64_t count)
  {const auto s=op.ReadTerrainDirectSource(world);Require(s.ColumnsUpper()==count&&op.IsTerrainDirectSourceCurrent(world,s),"actual retained cooperative direct source");return s;}
  static void Finish(Session &op,UWorld &world)
  {size_t ticks=0;while(!op.AdvanceGeneration(world,4096)&&++ticks<10000){}Require(ticks<10000&&op.Gen.GenColumnIndex==op.Gen.GenColumnQueue.size(),"finite actual cooperative direct grid completion");}
  static size_t Contained(const UWorld &world,const Rect &r,glm::ivec3 predecessor)
  {size_t columns=0;bool okay=true;world.BlockWorld.GetChunkManager().ForEachTerrainDataColumn([&](glm::ivec3 c){if(c==predecessor)return;++columns;okay&=r.Contains(c.x,c.z);});Require(okay,"actual generated output inside prewrite declaration");return columns;}
  static void Prefab(UObjectLibrary &objects,UBlockRegistry &registry,const std::filesystem::path &folder,bool wide)
  {
    Require(std::filesystem::create_directories(folder),"fresh actual authored direct prefab");std::ofstream out(folder/"fire_patch.json");
    out<<(wide?R"({"blocks":[{"dx":0,"dy":0,"dz":0,"type":"stone"},{"dx":0,"dy":1,"dz":0,"type":"stone"},{"dx":-34,"dy":0,"dz":-16,"type":"stone"},{"dx":24,"dy":0,"dz":20,"type":"stone"}]})":R"({"blocks":[{"dx":0,"dy":0,"dz":0,"type":"stone"},{"dx":0,"dy":1,"dz":0,"type":"stone"}]})");out.close();objects.Load(folder.string(),registry);
    Require(objects.GetShared("fire_patch")!=nullptr,"actual authored prefab installed");
  }
  static Json Run(const std::filesystem::path &report)
  {
    Require(UWorldGenRefs::LoadFromFile("content/worldgen_refs.json")&&UObjectFeatureConfigStorage::LoadFromFile("content/object_features.json")&&UWorldGenPack::LoadPackId("default"),"production direct content inputs");
    UObjectLibrary objects;UWorld world(nullptr,nullptr);CooperativeTerrainInputSourceProbe::Configure(world);world.ObjectLibrary=&objects;
    const glm::ivec3 edit(-2000,15,2000),prior=UChunkManager::WorldToChunk(edit);world.BlockWorld.SetBlock(edit,8);
    Session op;View(op,world,0);op.BeginLoad(world,"unused-direct-source");op.InitGenerationGrid(world,true);op.AdvanceGeneration(world,1);
    const auto first=op.ReadTerrainDirectSource(world);const bool data=world.BlockWorld.GetBlock({-1,3,-17})==9&&world.BlockWorld.GetBlock(edit)==8;
    const std::array<bool,3> boundary{op.Gen.GridReady&&op.Gen.GenColumnQueue.size()==9409&&op.Gen.GenChunkQueue.size()==49&&op.Direct.Attempts==1,
      data&&op.Gen.GenColumnIndex==1,first.ColumnsUpper()==49&&op.IsTerrainDirectSourceCurrent(world,first)};
    if(boundary!=std::array<bool,3>{true,true,true})return {{"schema","cooperative-terrain-direct-k03.v1"},{"status","FAIL"},{"boundary_checks",boundary},{"boundary_data_preserved",data},{"exception","actual cooperative direct prewrite source boundary"},{"N12_complete",false}};
    Finish(op,world);const auto flat=View(op,world,49);Require(Contained(world,flat.envelope,prior)==49&&op.Input.PredecessorColumns==1&&world.BlockWorld.GetBlock(edit)==8,"actual Flat full grid and independent predecessor edit");

    const auto grid=CooperativeGenerationGrid::From(-1,-17,1,1,1);
    Require(grid&&grid->samples==9409&&grid->columns.CheckedCount()==49&&grid->worker_samples==12544,"actual signed grid arithmetic retains97x97/49/12544");
    Require(CooperativeGenerationGrid::From(INT_MAX-48,INT_MIN+48,1,1,1)&&!CooperativeGenerationGrid::From(INT_MAX-47,0,1,1,1)&&
      !CooperativeGenerationGrid::From(0,INT_MIN+47,1,1,1)&&!CooperativeGenerationGrid::From(0,0,INT_MAX,1,1)&&
      !CooperativeGenerationGrid::From(0,0,1,INT_MAX,1)&&!CooperativeGenerationGrid::From(0,0,2000,1,1),"exact coordinate and int progress/radius limits refuse explicitly");
    const auto capacity=op.Gen.GenColumnQueue.capacity();world.RenderDistanceChunks=INT_MAX;bool rejected=false;
    try{op.InitGenerationGrid(world,true);}catch(const std::length_error &){rejected=true;}
    Require(rejected&&!op.Gen.GridReady&&op.Gen.GenColumnQueue.capacity()==capacity&&world.BlockWorld.GetBlock(edit)==8,"actual invalid grid refuses before queue growth and preserves old data");world.RenderDistanceChunks=1;
    world.PhysicsFlags.EnableCollisionReadinessGate=true;const auto collision=world.PhysicsBudgetConfig.CollisionSafetyRadiusChunks;world.PhysicsBudgetConfig.CollisionSafetyRadiusChunks=INT_MAX;rejected=false;
    try{op.InitGenerationGrid(world,true);}catch(const std::length_error &){rejected=true;}
    Require(rejected&&op.Gen.GenColumnQueue.capacity()==capacity,"actual collision radius overflow rejects before queue growth");world.PhysicsBudgetConfig.CollisionSafetyRadiusChunks=collision;world.PhysicsFlags.EnableCollisionReadinessGate=false;
    UNullProgressSink sink;rejected=false;try{op.HandlePhaseGenerateColumns(world,sink,INT_MAX);}catch(const std::length_error &){rejected=true;}Require(rejected,"actual per-tick sample budget multiplication checked");
    ProceduralSettings legacy=world.GetProceduralSettings();legacy.Generator=ProceduralGenerator::Heightmap;legacy.MinHeight=0;legacy.MaxHeight=15;legacy.FillWater=false;
    world.BlockWorld.Clear();world.SetProceduralSettings(legacy);op.BeginLoad(world,"unused-direct-source");op.InitGenerationGrid(world,true);Finish(op,world);
    const auto hash=View(op,world,49);Require(Contained(world,hash.envelope,prior)==49,"actual LegacyHash full direct grid fits declared49 columns");

    const auto root=std::filesystem::path(report.string()+".data-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Prefab(objects,*world.BlockRegistry,root/"wide",true);ProceduralSettings rich=legacy;rich.Generator=ProceduralGenerator::Overworld;
    rich.MinHeight=0;rich.MaxHeight=64;rich.SeaLevel=0;rich.TerrainBackendMode=TerrainBackend::Heightmap;rich.WorldGenProfileVersion=3;
    rich.Ravines.enabled=false;rich.FillWater=rich.FillLava=false;rich.FillFire=true;
    rich.EnableTrees=rich.EnableGroundCover=rich.EnableDecoration=rich.EnableStructures=rich.EnableOres=rich.EnableCaves=false;
    world.BlockWorld.Clear();world.SetProceduralSettings(rich);world.SetSpawnPoint({-1.f,3.f,-33.f});world.BlockWorld.SetBlock(edit,8);op.BeginLoad(world,"unused-direct-source");op.InitGenerationGrid(world,true);Finish(op,world);
    const auto wide=View(op,world,110);const auto wide_columns=Contained(world,wide.envelope,prior);Require(wide_columns>49&&wide.last_extent.min_x==-34&&wide.last_extent.max_x==24,"actual configured authored prefab crosses base grid footprint");
    const auto base=Rect::FromBlocks(op.Gen.GenPatchMinX,op.Gen.GenPatchMaxX,op.Gen.GenPatchMinZ,op.Gen.GenPatchMaxZ);glm::ivec3 escaped(0);BlockId escaped_id=0;
    world.BlockWorld.GetChunkManager().ForEachChunk([&](const UChunk &chunk){const auto c=chunk.GetCoord();if(escaped_id||glm::ivec3(c.x,0,c.z)==prior||base.Contains(c.x,c.z))return;
      for(int z=0;z<CHUNK_SIZE&&!escaped_id;++z)for(int y=0;y<CHUNK_SIZE&&!escaped_id;++y)for(int x=0;x<CHUNK_SIZE&&!escaped_id;++x)if(const auto id=chunk.GetBlockLocal({x,y,z})){escaped=c*CHUNK_SIZE+glm::ivec3(x,y,z);escaped_id=id;}});
    Require(escaped_id!=0,"actual authored output outside base49 is retained for configuration transition proof");
    auto external=rich;external.FillFire=false;world.SetProceduralSettings(external,false);Require(op.IsTerrainDirectSourceCurrent(world,wide),"external settings do not rewrite recorded earlier producer facts");
    op.InitGenerationGrid(world,true);op.AdvanceGeneration(world,1);const auto actual_old=View(op,world,110);
    Require(actual_old.last_extent.min_x==-34&&actual_old.last_extent.max_x==24,"actual configured pipeline used instead of new external settings");
    Prefab(objects,*world.BlockRegistry,root/"narrow",false);op.AdvanceGeneration(world,1);const auto narrow=View(op,world,110);
    Require(narrow.last_extent.min_x==0&&narrow.last_extent.max_x==0&&world.BlockWorld.GetBlock(escaped)==escaped_id&&!op.IsTerrainDirectSourceCurrent(world,actual_old),"narrow new declaration cannot shrink earlier wide output envelope");
    ProceduralSettings simple=legacy;simple.Generator=ProceduralGenerator::Flat;world.SetProceduralSettings(simple);op.InitGenerationGrid(world,true);op.AdvanceGeneration(world,1);
    Require(View(op,world,110).last_extent.max_x==0&&world.BlockWorld.GetBlock(escaped)==escaped_id&&world.BlockWorld.GetBlock(edit)==8,"actual replacement pipeline retains old declared domain and values");
    world.SetSpawnPoint({-1.f,3.f,-17.f});

    struct Custom final:IUWorldGenPipeline
    {Session &session;UWorld &world;bool before{};Custom(WorldGenContext ctx,Session &s,UWorld &w):IUWorldGenPipeline(std::move(ctx)),session(s),world(w){}
      void GenerateColumn(int,int)override{const auto s=session.ReadTerrainDirectSource(world);before=!s.Complete()&&s.attempts==s.published;Ctx.World.SetBlock({4000,15,4000},8);}int SurfaceYAt(int,int)const override{return 15;}};
    op.BeginLoad(world,"unused-direct-source");world.WorldGen=std::make_unique<Custom>(Context(world.BlockWorld,*world.BlockRegistry,simple),op,world);op.InitGenerationGrid(world,true);op.AdvanceGeneration(world,1);
    Require(!op.ReadTerrainDirectSource(world).Complete()&&static_cast<Custom*>(world.WorldGen.get())->before&&world.BlockWorld.GetBlock({4000,15,4000})==8,"custom actual producer source unknown before data writes without dropping data");
    struct Derived final:UComposableWorldGenerator{using UComposableWorldGenerator::UComposableWorldGenerator;void GenerateColumn(int x,int z)override{UComposableWorldGenerator::GenerateColumn(x,z);GetContext().World.SetBlock({4016,15,4000},8);}};
    op.BeginLoad(world,"unused-direct-source");ComposableWorldGenConfig config;config.TerrainMode=ComposableTerrainMode::Flat;
    world.WorldGen=std::make_unique<Derived>(Context(world.BlockWorld,*world.BlockRegistry,simple),config);op.InitGenerationGrid(world,true);op.AdvanceGeneration(world,1);
    Require(!op.ReadTerrainDirectSource(world).Complete()&&world.BlockWorld.GetBlock({4016,15,4000})==8,"derived override is not accepted as exact builtin producer");
    world.SetProceduralSettings(simple);op.BeginLoad(world,"unused-direct-source");auto *generator=dynamic_cast<UComposableWorldGenerator*>(world.WorldGen.get());Require(generator!=nullptr,"actual callback producer");
    generator->GetContext().OnColumnMeshDirty=[&](int,int,int,int){world.BlockWorld.SetBlock({4032,15,4000},8);};op.InitGenerationGrid(world,true);op.AdvanceGeneration(world,1);
    Require(!op.ReadTerrainDirectSource(world).Complete()&&world.BlockWorld.GetBlock({4032,15,4000})==8,"custom write callback remains unknown and preserves actual data");
    struct UnknownFeature final:IObjectFeaturePlacementStrategy{bool Place(WorldGenContext &,int,int,int,const ObjectFeatureRule &)const override{return false;}};
    const auto mode=static_cast<ObjectFeatureRuleMode>(194);Require(UObjectFeaturePlacementStrategyRegistry::Register(mode,std::make_shared<UnknownFeature>()),"actual unknown strategy registered");
    ObjectFeatureConfig features;ObjectFeatureRule rule;rule.Mode=mode;features.Decoration.push_back(rule);auto with_unknown=rich;with_unknown.EnableDecoration=true;
    world.SetProceduralSettings(with_unknown);generator=dynamic_cast<UComposableWorldGenerator*>(world.WorldGen.get());generator->GetContext().ObjectFeatures=&features;
    op.BeginLoad(world,"unused-direct-source");op.InitGenerationGrid(world,true);op.AdvanceGeneration(world,1);Require(!op.ReadTerrainDirectSource(world).Complete()&&world.BlockWorld.HasAnyNonAir(),"actual unknown configured feature source rejects while terrain stays usable");

    struct TooWide final:IObjectFeaturePlacementStrategy
    {bool Place(WorldGenContext &,int,int,int,const ObjectFeatureRule &)const override{return false;}
      std::optional<WorldGenWriteExtent> WriteExtent(const WorldGenContext &,const ObjectFeatureRule &)const override{return WorldGenWriteExtent{0,INT_MAX,0,0};}};
    const auto excessive_mode=static_cast<ObjectFeatureRuleMode>(195);Require(UObjectFeaturePlacementStrategyRegistry::Register(excessive_mode,std::make_shared<TooWide>()),"actual declared but unaddressable feature strategy");
    features.Decoration.front().Mode=excessive_mode;op.BeginLoad(world,"unused-direct-source");op.InitGenerationGrid(world,true);rejected=false;
    try{op.AdvanceGeneration(world,1);}catch(const std::length_error &){rejected=true;}
    Require(rejected&&!op.Gen.GenColumnIndex&&!op.ReadTerrainDirectSource(world).Complete()&&world.BlockWorld.GetBlock(edit)==8,"known unaddressable declaration refuses before producer call and preserves data");
    UWorld target(nullptr,nullptr);CooperativeTerrainInputSourceProbe::Configure(target);world.WorldGen=std::make_unique<UComposableWorldGenerator>(Context(target.BlockWorld,*target.BlockRegistry,simple),config);
    op.BeginLoad(world,"unused-direct-source");op.InitGenerationGrid(world,true);op.AdvanceGeneration(world,1);
    Require(!op.ReadTerrainDirectSource(world).Complete()&&target.BlockWorld.GetBlock({-1,3,-17})==9,"actual foreign context target cannot qualify submitting world source");

    UWorld refused_world(nullptr,nullptr);CooperativeTerrainInputSourceProbe::Configure(refused_world);Session refused_op;refused_op.BeginLoad(refused_world,"unused-direct-source");refused_op.InitGenerationGrid(refused_world,false);refused_op.AdvanceGeneration(refused_world,1);View(refused_op,refused_world,49);
    refused_world.SetSpawnPoint({4000.f,3.f,4000.f});refused_op.InitGenerationGrid(refused_world,true);bool refused=false;
    {observation::Scope deny(0);try{refused_op.AdvanceGeneration(refused_world,1);}catch(const std::bad_alloc &){refused=true;}}
    const auto partial=refused_op.ReadTerrainDirectSource(refused_world);Require(refused&&partial.Complete()&&*partial.ColumnsUpper()>49&&refused_world.BlockWorld.GetBlock({0,3,0})==9,"actual refusal retains prewrite envelope and earlier partial grid data");
    refused_op.Cancel();const auto cancelled=refused_op.ReadTerrainDirectSource(refused_world);Require(cancelled.Complete()&&cancelled.ColumnsUpper()==partial.ColumnsUpper()&&!refused_op.IsTerrainDirectSourceCurrent(refused_world,partial),"cancel retains declared direct inputs and invalidates old active view");
    refused_op.BeginSave(refused_world,"unused-direct-source");View(refused_op,refused_world,0);Require(!refused_op.IsTerrainDirectSourceCurrent(refused_world,cancelled),"new operation epoch cannot reuse prior direct view");

    world.SetProceduralSettings(simple);op.BeginLoad(world,"unused-direct-source");op.InitGenerationGrid(world,true);op.AdvanceGeneration(world,1);const auto good=View(op,world,49);
    auto missing=good;++missing.attempts;auto zero=good;zero.epoch=0;auto overflow=good;overflow.envelope={INT64_MIN,INT64_MAX,0,0};auto forged=good;++forged.last_extent.max_x;
    Require(!missing.Complete()&&!zero.Complete()&&!overflow.ColumnsUpper()&&!op.IsTerrainDirectSourceCurrent(world,forged),"missing zero overflow and forged direct source reject");
    Require(!op.IsTerrainDirectSourceCurrent(refused_world,good)&&!refused_op.IsTerrainDirectSourceCurrent(world,good),"foreign world/session direct source rejects");
    CooperativeTerrainDirectSource expired;Session detached;{UWorld ephemeral(nullptr,nullptr);CooperativeTerrainInputSourceProbe::Configure(ephemeral);detached.BeginSave(ephemeral,"unused-direct-source");expired=View(detached,ephemeral,0);}Require(!expired.Complete()&&expired.clock.expired(),"weak direct source does not retain retired manager");
    const auto identity=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();const auto strong=identity.use_count();const auto index=op.Gen.GenColumnIndex;size_t queries=SIZE_MAX;bool query_okay=true;
    {observation::Scope deny(0);for(int i=0;i<8;++i){const auto s=op.ReadTerrainDirectSource(world);query_okay&=s.ColumnsUpper()==49&&op.IsTerrainDirectSourceCurrent(world,s);}queries=observation::Snapshot().attempts;}
    Require(query_okay&&!queries&&identity.use_count()==strong&&op.Gen.GenColumnIndex==index&&world.BlockWorld.GetBlock(edit)==8,"eight actual direct queries allocate0 and preserve strong counts/progress/data");
    size_t factory=0,model=0;{observation::Scope measured;{auto fresh=std::make_unique<Session>();StlSourceStorage storage;storage.Hash(fresh->Save.WrittenColumns);factory=observation::Snapshot().live;model=sizeof(Session)+storage.bytes.requested;Require(storage.bytes.supported&&factory==model,"fixed per-session direct metadata matches actual default factory");}Require(!observation::Snapshot().live&&!observation::Snapshot().blocks,"direct metadata factory final0");}
    op.Cancel();refused_op.Cancel();detached.Cancel();
    return {{"schema","cooperative-terrain-direct-k03.v1"},{"status","PASS_SCOPED_N12_II_K03_DIRECT_WRITE_SOURCE"},{"boundary_checks",boundary},{"boundary_data_preserved",data},
      {"cases",{{"C1",true},{"C2",true},{"C3",true},{"C4",true},{"C5",true},{"C6",true},{"C7_positive_boundary",true}}},
      {"grid_samples",9409},{"grid_chunk_columns",49},{"grid_worker_samples",12544},{"flat_columns",49},{"legacy_columns",49},{"wide_columns_upper",110},{"wide_actual_columns",wide_columns},
      {"old_output_preserved_after_config_library_pipeline_changes",true},{"custom_and_unknown_producer_data_preserved",true},{"ordinary_refusal_preserves_prewrite_domain",true},
      {"source_query_count",8},{"source_query_requests",queries},{"factory_bytes",factory},{"factory_model",model},{"fixed_direct_metadata_bytes",sizeof(Session::FDirectState)},
      {"new_per_column_fields",0},{"worker_entry_handoff_source_qualified",false},{"N12_complete",false},{"whole_N_qualified",false}};
  }
};
}
