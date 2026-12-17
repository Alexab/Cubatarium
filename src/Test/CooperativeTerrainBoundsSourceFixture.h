#pragma once
#include "Test/TerrainIoInstallSourceFixture.h"
#include "World/Core/WorldCooperativeOps.h"
#include "WorldGen/Core/WorldGenSets.h"
#include "WorldGen/Pipelines/WorldGenStageRunner.h"
#include <set>

namespace cutum
{
struct CooperativeTerrainBoundsSourceProbe
{
  using Json=nlohmann::json;using Rect=TerrainColumnRectangle;
  static void Require(bool okay,const char *message){if(!okay)throw std::runtime_error(message);}
  static Json Run(const std::filesystem::path &report)
  {
    auto defs=std::make_shared<UBlockDefinitionStorage>();BlockDefinition bedrock,stone,grass;
    bedrock.Name="bedrock";stone.Name="stone";grass.Name="grass";
    bedrock.Physics=stone.Physics=grass.Physics=BlockPhysicsProfile::Solid();
    defs->ReplaceAll({{7,bedrock},{8,stone},{9,grass}},{{"bedrock",7},{"stone",8},{"grass",9}});
    UWorld world(nullptr,nullptr);world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,defs);
    world.BlockWorld.SetFluidDefinitions(defs.get());ProceduralSettings settings;settings.Generator=ProceduralGenerator::Flat;
    settings.MinHeight=0;settings.MaxHeight=15;settings.FlatSurfaceY=3;settings.FillWater=false;
    settings.AsyncChunkGeneration=false;settings.AsyncChunkIo=false;settings.AsyncRelight=false;world.SetProceduralSettings(settings);
    world.SetRenderDistanceChunks(1);world.PhysicsFlags.EnableCollisionReadinessGate=false;
    world.SetSpawnPoint({-1.f,3.f,-17.f});world.SetLightingRelightDeferred(true);
    const auto root=std::filesystem::path(report.string()+".data-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Require(std::filesystem::create_directories(root),"fresh checked cooperative bounds fixture");world.SetWorldFolderPath(root.string());TerrainIoInstallSourceProbe::Wait(world);
    UBlockWorld input;const glm::ivec3 inside(-1,0,-2),outside(8,0,-7),edit(4,15,5);
    input.SetBlock(inside*CHUNK_SIZE+edit,9);input.SetBlock(outside*CHUNK_SIZE+edit,8);auto &storage=world.GetChunkStorage();
    for(auto coord:{inside,outside})Require(storage.SaveChunk(coord,*input.GetChunkManager().GetChunk(coord),root.string(),*world.BlockRegistry),"write only actual owned cooperative input frames");
    storage.SetWriteFormat(ChunkWriteFormat::Json);Require(storage.SaveChunk(inside,*input.GetChunkManager().GetChunk(inside),root.string(),*world.BlockRegistry),"alternate legacy format of same XZ");storage.SetWriteFormat(ChunkWriteFormat::Binary);
    std::ofstream(root/"chunks"/"ignored.txt")<<"owned fixture";
    UWorldCooperativeSession op;op.BeginLoad(world,root.string());op.ChunkScanCursor=std::filesystem::directory_iterator(root/"chunks");int batches=0;bool done=false;
    while(!done&&batches++<8)done=op.ScanChunkFilesBatch(0);
    Require(done&&batches==4&&op.ChunkFiles.size()==3,"actual incremental scan produces3 unique file candidates and ignores unrelated extension");
    std::sort(op.ChunkFiles.begin(),op.ChunkFiles.end());const auto before=op.GetTerrainColumnBounds(std::nullopt);UNullProgressSink sink;
    op.HandlePhaseLoadChunks(world,sink,8);const auto retired=op.GetTerrainColumnBounds(std::nullopt);
    const bool data=world.BlockWorld.GetBlock(inside*CHUNK_SIZE+edit)==9&&world.BlockWorld.GetBlock(outside*CHUNK_SIZE+edit)==8;
    const std::array<bool,3> boundary{before.legacy_file_candidates==3&&retired.legacy_file_candidates==3&&op.ChunkFiles.capacity()==0,
      data&&world.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount()==2,
      before.CombinedUpper(false)==3&&retired.CombinedUpper(false)==3&&retired.CombinedUpper(true)==3};
    if(boundary!=std::array<bool,3>{true,true,true})return {{"schema","cooperative-terrain-bounds-k01.v1"},{"status","FAIL"},
      {"boundary_checks",boundary},{"boundary_data_preserved",data},{"exception","actual cooperative spatial-disk cardinality source boundary"},{"N12_complete",false}};

    const std::array<Rect,6> rectangles{Rect{},Rect{-2,-2,-1,-1},Rect{-3,1,-2,2},Rect{-1,3,0,2},Rect{0,2,-3,1},Rect{2,4,2,4}};
    size_t oracle_cases=0;
    for(const auto &a:rectangles)for(const auto &b:rectangles)
    {
      std::set<std::pair<int64_t,int64_t>> cells;
      for(const auto &r:std::array<Rect,2>{a,b})for(auto x=r.min_x;x<=r.max_x;++x)for(auto z=r.min_z;z<=r.max_z;++z)cells.emplace(x,z);
      CooperativeTerrainBounds joined;joined.spatial_disk=a;joined.synchronous=joined.worker=b;
      Require(joined.CombinedUpper(false)==cells.size()&&joined.CombinedUpper(true)==cells.size(),"checked union equals independent enumerated grid oracle");++oracle_cases;
    }
    Require(Rect{}.CheckedCount()==0&&Rect{-2,-2,-1,-1}.CheckedCount()==1&&Rect::FromBlocks(-17,-1,-33,-17).CheckedCount()==4,"empty one and negative floor rectangle counts");
    const Rect axis_over{INT64_MIN,INT64_MAX,0,0},exact{INT64_MIN,INT64_MAX-1,0,0},product_over{INT64_MIN,INT64_MAX-1,0,1};
    Require(!axis_over.CheckedCount()&&exact.CheckedCount()==UINT64_MAX&&!product_over.CheckedCount()&&
      Rect{0,INT64_MAX,0,0}.CheckedCount()==uint64_t{1}<<63&&!Rect{0,INT64_MAX,0,1}.CheckedCount(),"exact uint64 boundary and width/product overflow reject");
    bool threw=false;try{(void)axis_over.Count();}catch(const std::overflow_error&){threw=true;}Require(threw,"legacy Count cannot silently wrap or saturate unrepresentable result");
    CooperativeTerrainBounds sum;sum.synchronous=sum.worker=Rect{};sum.legacy_file_candidates=SIZE_MAX;
    Require(sum.CombinedUpper(false)==SIZE_MAX,"exact legacy candidate boundary");sum.spatial_disk={0,0,0,0};Require(!sum.CombinedUpper(false),"legacy plus1 overflow rejects");
    --sum.legacy_file_candidates;Require(sum.CombinedUpper(false)==SIZE_MAX,"exact legacy plus1 remains representable");
    sum.spatial_disk=axis_over;Require(!sum.CombinedUpper(false),"unrepresentable disk cardinality rejects union");sum.spatial_disk={};sum.worker.reset();Require(!sum.CombinedUpper(true),"unknown selected generation source refuses even with known disk input");
    sum.spatial_known=false;Require(!sum.CombinedUpper(false),"unknown spatial source refuses");
    Require(!Rect::CheckedAdd(INT64_MAX,1)&&!Rect::CheckedAdd(INT64_MIN,-1)&&Rect::CheckedAdd(INT64_MIN,INT64_MAX)==-1&&
      !Rect::CheckedChunkOrigin(INT64_MAX)&&Rect::CheckedChunkOrigin(INT64_MIN/CHUNK_SIZE)==INT64_MIN,"checked offset additions and aligned chunk origin arithmetic");
    const WorldGenWriteExtent wide{-34,24,-16,20},invalid{1,2,-1,1},huge{INT64_MIN,INT64_MAX,INT64_MIN,INT64_MAX};
    Require(!Rect::ExpandedBlocks(INT64_MAX,INT64_MAX,0,0,{},true)&&!Rect::ExpandedBlocks(INT64_MIN,INT64_MIN,0,0,wide,false)&&
      !Rect::ExpandedBlocks(-16,16,-16,16,invalid,false)&&!Rect::ExpandedBlocks(-16,16,-16,16,huge,true),"unaddressable malformed and overflow extents remain unknown");

    op.InitGenerationGrid(world,true);auto *generator=dynamic_cast<UComposableWorldGenerator*>(world.WorldGen.get());Require(generator!=nullptr,"actual cooperative Flat generator");
    const auto extents=GetWorldGenWriteExtents(*generator);Require(bool(extents),"actual corresponding direct/worker Flat configuration extents");
    const auto planned=op.GetTerrainColumnBounds(extents);Require(planned.synchronous&&planned.worker&&planned.synchronous->CheckedCount()==49&&planned.worker->CheckedCount()==49&&
      planned.CombinedUpper(false)==52&&planned.CombinedUpper(true)==52,"actual signed cooperative generation input preserves legacy3 plus Flat49 source");
    op.Spatial.SpatialCenter=inside;op.Spatial.SpatialRadius=2;op.Spatial.SpatialColumnQueue.push_back(inside);op.CompletedChunkFileCount=0;
    const auto spatial=op.GetTerrainColumnBounds(extents),unknown=op.GetTerrainColumnBounds(std::nullopt),widened=op.GetTerrainColumnBounds(WorldGenWriteExtents{wide,wide});
    Require(spatial.spatial_disk.CheckedCount()==25&&spatial.CombinedUpper(false)==49&&spatial.CombinedUpper(true)==49&&
      !unknown.CombinedUpper(false)&&!unknown.CombinedUpper(true)&&widened.synchronous&&widened.worker&&
      widened.synchronous->CheckedCount()==110&&widened.worker->CheckedCount()==120&&widened.CombinedUpper(false)==110&&widened.CombinedUpper(true)==120,"actual input getter preserves spatial overlap25/49 and widened direct110 worker120 source");
    Require(!op.GetTerrainColumnBounds(WorldGenWriteExtents{huge,huge}).CombinedUpper(false)&&!op.GetTerrainColumnBounds(WorldGenWriteExtents{invalid,invalid}).CombinedUpper(true),"actual producer getter rejects malformed/overflow offset input");
    op.Spatial.SpatialRadius=-1;Require(!op.GetTerrainColumnBounds(extents).CombinedUpper(false),"invalid spatial plan cannot qualify as empty");op.Spatial.SpatialRadius=2;
    bool query_okay=true;size_t query_attempts=SIZE_MAX;
    {
      observation::Scope refuse(0);
      for(int i=0;i<8;++i){const auto current=op.GetTerrainColumnBounds(extents);const auto bad=op.GetTerrainColumnBounds(WorldGenWriteExtents{huge,huge});
        query_okay&=current.CombinedUpper(false)==49&&current.CombinedUpper(true)==49&&!bad.CombinedUpper(false)&&!axis_over.CheckedCount();}
      query_attempts=observation::Snapshot().attempts;
    }
    Require(query_okay&&!query_attempts&&data&&world.BlockWorld.GetBlock(inside*CHUNK_SIZE+edit)==9&&world.BlockWorld.GetBlock(outside*CHUNK_SIZE+edit)==8,"eight valid/unknown/overflow geometry queries allocate0 and preserve actual edits");
    op.Cancel();
    return {{"schema","cooperative-terrain-bounds-k01.v1"},{"status","PASS_SCOPED_N12_I_K01_CHECKED_COOPERATIVE_BOUNDS"},{"boundary_checks",boundary},{"boundary_data_preserved",data},
      {"oracle_union_cases",oracle_cases},{"scan_batches",batches},{"legacy_candidates",3},{"legacy_observed_columns",2},{"candidate_paths_retired",true},
      {"flat_direct_columns",49},{"flat_worker_columns",49},{"legacy_plus_flat",52},{"spatial_disk_columns",25},{"spatial_plus_flat",49},
      {"wide_direct_columns",110},{"wide_worker_columns",120},{"checked_width_product_sum_offset_controls",true},{"legacy_count_overflow_throws",threw},
      {"source_query_count",8},{"source_query_requests",query_attempts},{"engine_session_fields_added",0},{"actual_saved_edits_preserved",true},
      {"complete_input_predecessor_and_output_source_qualified",false},{"N12_complete",false},{"whole_N_qualified",false}};
  }
};
}
