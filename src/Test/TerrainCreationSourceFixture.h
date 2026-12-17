#pragma once
#include "Test/OrdinaryNewObservation.h"
#include "Blocks/BlockRegistry.h"
#include "World/Core/BlockWorld.h"
#include "World/Chunks/ChunkGenerationToken.h"
#include "World/IO/BinaryChunkSerializer.h"
#include <nlohmann/json.hpp>
#include <new>

namespace cutum
{
struct TerrainCreationSourceProbe
{
  using Json=nlohmann::json;
  static void Require(bool okay,const char *why)
  {if(!okay)throw std::runtime_error(why);}
  static Json View(const UChunkManager &manager)
  {
    const auto s=manager.ReadTerrainCreationSource();
    return {{"covered",s.covered},{"declarations",s.declarations},{"epoch",s.epoch},
      {"revision",s.revision},{"input_revision",s.input_revision},{"complete",s.Complete()},
      {"columns_upper",s.ColumnsUpper()?Json(*s.ColumnsUpper()):Json(nullptr)},
      {"actual_resident_columns",manager.GetResidentTerrainColumnCount()}};
  }
  static void Current(const UChunkManager &manager,uint64_t upper)
  {
    const auto s=manager.ReadTerrainCreationSource();
    Require(s.ColumnsUpper()==upper&&manager.IsTerrainCreationSourceCurrent(s)&&
      manager.GetResidentTerrainColumnCount()<=upper,"current actual creation declarations bound the independently installed terrain");
  }
  static LoadedAirSlice Air(UBlockRegistry &registry,glm::ivec3 coord)
  {
    UChunk empty(coord);UBinaryChunkSerializer codec;
    const auto data=codec.Deserialize(codec.Serialize(coord,empty).bytes,coord,registry);
    const auto air=data.GetDecodedAirSlice(coord);Require(bool(air),"real validated codec produces decoded AIR");return *air;
  }
  static size_t Queries(const UChunkManager &manager)
  {
    const auto clock=manager.GetInputRevisionIdentity();const auto refs=clock.use_count();
    const auto original=manager.ReadTerrainCreationSource();auto stale=original;++stale.revision;
    bool okay=true;size_t attempts=SIZE_MAX;
    {observation::Scope refuse(0);for(int i=0;i<8;++i)
      {const auto s=manager.ReadTerrainCreationSource();okay&=s.Same(original)&&manager.IsTerrainCreationSourceCurrent(s)&&
        !manager.IsTerrainCreationSourceCurrent(stale)&&clock.use_count()==refs;}
      attempts=observation::Snapshot().attempts;}
    Require(okay&&!attempts&&clock.use_count()==refs,"eight passive current/stale queries allocate0 under persistent refusal and preserve strong owners");return attempts;
  }
  static Json Run()
  {
    UBlockRegistry registry(nullptr);UBlockWorld world;auto &manager=world.GetChunkManager();
    const glm::ivec3 first(-17,-1,33),air_coord(4,-3,-5);
    const auto decoded=Air(registry,air_coord);
    world.SetBlock(first,8);Require(manager.InstallLoadedAirSlice(decoded,{{4,0,-5},7},7,false),"actual boundary AIR install");
    const auto source=manager.ReadTerrainCreationSource();
    const std::array<bool,3> boundary{manager.GetResidentChunkCount()==1&&manager.GetResidentGeometryColumnCount()==1&&manager.HasDecodedTerrainSlice(air_coord),
      world.GetBlock(first)==8&&manager.HasLoadedAirSlice(air_coord)&&manager.HasDecodedTerrainSlice(air_coord)&&manager.GetResidentTerrainColumnCount()==2,
      source.declarations==std::array<uint64_t,2>{1,1}&&source.ColumnsUpper()==2&&manager.IsTerrainCreationSourceCurrent(source)};
    if(boundary!=std::array<bool,3>{true,true,true})return {{"schema","terrain-creation-source-n13-i.v1"},{"status","FAIL"},
      {"exception","actual common terrain creation source boundary"},{"boundary_checks",boundary},{"boundary_data_preserved",boundary[1]},
      {"source",View(manager)},{"N13_complete",false}};
    Json cases=Json::array();const auto pass=[&](const char *id,Json detail){cases.push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};

    UBlockWorld direct;auto &m=direct.GetChunkManager();Current(m,0);const auto empty_queries=Queries(m);
    bool declared_before=false;const glm::ivec3 cold(-33,-17,49);
    m.SetBeforeChunkAllocationFn([&]{const auto s=m.ReadTerrainCreationSource();declared_before=s.ColumnsUpper()==1&&m.GetResidentTerrainColumnCount()==0&&!m.HasChunk(UChunkManager::WorldToChunk(cold));});
    direct.SetBlock(cold,8);m.SetBeforeChunkAllocationFn({});Current(m,1);
    Require(declared_before&&direct.GetBlock(cold)==8,"real declaration precedes actual first fallible chunk allocation");
    pass("B1",{{"declared_before_allocation",declared_before},{"source",View(m)}});

    const auto prior=m.ReadTerrainCreationSource();direct.SetBlock(cold,9);direct.SetFluidState(cold,FluidCellState::Flowing(3).WithKind(FluidKind::Water));
    m.EnsureChunk(UChunkManager::WorldToChunk(cold));
    auto *chunk=m.GetChunk(UChunkManager::WorldToChunk(cold));direct.SetBlockInChunk(*chunk,cold,8);direct.SetFluidStateInChunk(*chunk,cold,FluidCellState::Flowing(2).WithKind(FluidKind::Water));
    Require(m.ReadTerrainCreationSource().declarations==prior.declarations&&!m.IsTerrainCreationSourceCurrent(prior),"existing-owner block/fluid/fast setters change content without declaring a new slice");
    direct.SetBlock({cold.x,cold.y-CHUNK_SIZE,cold.z},8);Current(m,2);
    direct.SetBlock({65,0,-97},BLOCK_AIR);Current(m,3);
    direct.SetFluidState({-97,17,113},FluidCellState::Flowing(3).WithKind(FluidKind::Water));Current(m,4);
    m.EnsureChunk({9,-5,-11});Current(m,5);
    direct.SetBlock({(std::numeric_limits<int>::min)(),0,(std::numeric_limits<int>::max)()},8);Current(m,6);
    const auto before_clear_fluid=m.ReadTerrainCreationSource();direct.ClearFluidState({300,300,300});
    Require(m.ReadTerrainCreationSource().Same(before_clear_fluid),"clearing fluid at an absent owner creates nothing");
    pass("B2",{{"source",View(m)},{"same_column_vertical_slices",2},{"signed_int_endpoints",true},{"existing_owner_declarations_unchanged",true}});

    UBlockWorld air_world;auto &a=air_world.GetChunkManager();
    Require(!a.InstallLoadedAirSlice(decoded,{{4,0,-5},7},7,true)&&!a.InstallLoadedAirSlice(decoded,{{4,0,-5},6},7,false),"cancelled/stale AIR refuses before declaration");Current(a,0);
    bool air_refused=false;{observation::Scope refuse(0);try{a.InstallLoadedAirSlice(decoded,{{4,0,-5},7},7,false);}catch(const std::bad_alloc &){air_refused=true;}}
    Require(air_refused&&!a.HasLoadedAirSlice(air_coord)&&!a.GetResidentTerrainColumnCount(),"ordinary first AIR allocation refusal precedes all terrain installation");Current(a,1);
    Require(a.InstallLoadedAirSlice(decoded,{{4,0,-5},7},7,false),"same actual decoded AIR retries");Current(a,2);
    Require(!a.InstallLoadedAirSlice(decoded,{{4,0,-5},7},7,false),"duplicate AIR refuses");Current(a,2);
    const auto materialized=air_coord*CHUNK_SIZE+glm::ivec3(1);air_world.SetBlock(materialized,8);Current(a,3);
    Require(a.HasDecodedTerrainSlice(air_coord)&&!a.HasLoadedAirSlice(air_coord)&&air_world.GetBlock(materialized)==8&&
      !a.InstallLoadedAirSlice(decoded,{{4,0,-5},7},7,false),"AIR materializes with decoded lineage and blocks duplicate replacement");Current(a,3);
    pass("B3",{{"source",View(a)},{"first_air_allocation_refused",true},{"token_cancel_duplicate_controls",4},{"materialized_data_and_lineage",true}});

    const auto old=m.ReadTerrainCreationSource();const glm::ivec3 retry(401,-65,-401);bool attempt_visible=false,refused=false;
    m.SetBeforeChunkAllocationFn([&]{attempt_visible=m.ReadTerrainCreationSource().ColumnsUpper()==7&&!m.HasChunk(UChunkManager::WorldToChunk(retry));throw std::bad_alloc{};});
    try{direct.SetBlock(retry,9);}catch(const std::bad_alloc &){refused=true;}m.SetBeforeChunkAllocationFn({});
    Require(refused&&attempt_visible&&direct.GetBlock(cold)==8&&!m.IsTerrainCreationSourceCurrent(old),"real preallocation refusal retains declaration and predecessor data");Current(m,7);
    direct.SetBlock(retry,9);Current(m,8);Require(direct.GetBlock(retry)==9&&direct.GetBlock(cold)==8,"actual retry preserves old data and installs new destination");
    const auto before_clear=m.ReadTerrainCreationSource();direct.Clear();Current(m,0);
    Require(!m.IsTerrainCreationSourceCurrent(before_clear)&&m.ReadTerrainCreationSource().epoch!=before_clear.epoch&&!m.GetResidentChunkCount(),"actual clear retires terrain before resetting declarations");
    pass("B4",{{"declared_refusal_visible",attempt_visible},{"retry_upper",8},{"clear_source",View(m)}});

    auto original=a.ReadTerrainCreationSource();air_world.SetBlock(materialized,9);
    Require(a.ReadTerrainCreationSource().declarations==original.declarations&&!a.IsTerrainCreationSourceCurrent(original),"same-cardinality changed data rejects stale source");
    original=a.ReadTerrainCreationSource();auto forged=original;forged.manager=&manager;
    Require(!a.IsTerrainCreationSourceCurrent(forged)&&!manager.IsTerrainCreationSourceCurrent(original),"foreign manager association rejects");
    forged=original;++forged.declarations[0];Require(!a.IsTerrainCreationSourceCurrent(forged),"forged declaration count rejects");
    forged=original;++forged.revision;Require(!a.IsTerrainCreationSourceCurrent(forged),"forged creation revision rejects");
    forged=original;forged.covered&=~2u;Require(!forged.Complete()&&!a.IsTerrainCreationSourceCurrent(forged),"missing source row rejects");
    forged=original;forged.declarations={UINT64_MAX,1};Require(!forged.ColumnsUpper()&&!a.IsTerrainCreationSourceCurrent(forged),"checked sum overflow rejects");
    forged=original;forged.overflow=true;Require(!forged.ColumnsUpper(),"producer overflow rejects");
    pass("B5",{{"same_cardinality_content_stale",true},{"foreign_missing_forged_overflow_controls",7}});

    alignas(UChunkManager) unsigned char storage[sizeof(UChunkManager)];
    auto *first_manager=new(storage) UChunkManager;const auto first_source=first_manager->ReadTerrainCreationSource();first_manager->~UChunkManager();
    Require(!first_source.Complete()&&first_source.clock.expired(),"actual destruction expires source without strong lifetime pin");
    auto *replacement=new(storage) UChunkManager;const bool replacement_rejects=!replacement->IsTerrainCreationSourceCurrent(first_source);replacement->~UChunkManager();
    Require(replacement_rejects,"actual same-address replacement has a different physical clock");
    pass("B6",{{"destroyed_source_expired",true},{"same_address_replacement_rejects",replacement_rejects},{"manager_bytes",sizeof(UChunkManager)}});

    const auto active_queries=Queries(a);size_t factory=0,model=0;bool factory_supported=false;size_t retired=SIZE_MAX;
    {observation::Scope measured;{UBlockWorld scratch;const auto s=scratch.InspectPipelineScratchStorage(true);const auto layout=UBlockWorld::GetPipelineScratchStorageLayout();
      factory=observation::Snapshot().live;for(const auto bytes:layout)model+=bytes;
      factory_supported=s.supported&&s.metadata==layout[0]&&s.memo==layout[1]&&s.controls==layout[2]&&factory==model;}
      retired=observation::Snapshot().live;}
    Require(factory_supported&&!retired,"actual default scratch factory requests equal unchanged allocator model and retire0");
    pass("B7",{{"empty_query_requests",empty_queries},{"active_and_stale_query_requests",active_queries},{"queries_per_state",8},
      {"factory_bytes",factory},{"factory_model",model},{"factory_retired_bytes",retired},{"fixed_state_bytes",sizeof(TerrainCreationState)}});
    return {{"schema","terrain-creation-source-n13-i.v1"},{"status","PASS_SCOPED_N13_COMMON_CREATION_SOURCE"},
      {"boundary_checks",boundary},{"boundary_data_preserved",true},{"cases",cases},{"N13_complete",false},{"whole_N_qualified",false}};
  }
};
}
