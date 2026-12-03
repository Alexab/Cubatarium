#pragma once
#include "Blocks/BlockRegistry.h"
#include "Core/FrameDeadline.h"
#include "World/Chunks/ChunkStreamer.h"
#include "World/IO/BinaryChunkSerializer.h"
#include "World/IO/TerrainSliceLoad.h"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>

namespace cutum::terrain_residency_source_fixture
{
using Json=nlohmann::json;using Cell=TerrainResidencyCell;
inline void Require(bool value,const char *why)
{if(!value){observation::State.fail_after=SIZE_MAX;throw std::runtime_error(why);}}
inline Json View(const TerrainResidencySource &s)
{return {{"complete",s.Complete()},{"covered",s.covered},{"revision",s.revision},{"counts",s.counts}};}
inline Json View(const TerrainColumnAdmissionSource &s)
{return {{"supported",s.supported},{"overflow",s.overflow},{"keep_radius",s.keep_radius},{"unload_margin",s.unload_margin},
  {"required_radius",s.required.radius},{"required_center",{s.required.center.x,s.required.center.y,s.required.center.z}},
  {"entry",s.entry_reserve},{"keep_columns",s.keep_columns},{"required_columns",s.required_columns},{"threshold",s.ordinary_threshold}};}
inline void Air(UBlockWorld &world,UBlockRegistry &registry,glm::ivec3 coord)
{
  UChunk source(coord);UBinaryChunkSerializer codec;
  const auto decoded=codec.Deserialize(codec.Serialize(coord,source).bytes,coord,registry);
  Require(decoded.GetDecodedAirSlice(coord).has_value()&&ApplyTerrainSliceLoad(world,coord,&decoded,nullptr,
      {{coord.x,0,coord.z},7},7,false),"actual signed codec AIR installation");
}
inline void Mixed(UBlockWorld &world,UBlockRegistry &registry)
{
  world.SetBlock(glm::ivec3(-3,-4,4)*CHUNK_SIZE,8);
  world.SetBlock(glm::ivec3(-3,0,4)*CHUNK_SIZE,8);
  Air(world,registry,{-7,-3,9});Air(world,registry,{-3,-2,4});
}
inline bool MixedValues(const UChunkManager &manager)
{
  return manager.HasChunk({-3,-4,4})&&manager.HasChunk({-3,0,4})&&
    manager.HasLoadedAirSlice({-7,-3,9})&&manager.HasLoadedAirSlice({-3,-2,4})&&
    !manager.HasChunk({-7,-3,9})&&manager.HasDecodedTerrainSlice({-7,-3,9})&&
    manager.GetResidentTerrainColumnCount()==2&&manager.GetResidentGeometryColumnCount()==1;
}
inline void Queries(const UChunkManager &manager,const UChunkStreamer &streamer)
{
  const auto clock=manager.GetInputRevisionIdentity();const auto strong=clock.use_count();
  {observation::Scope refuse(0);
    for(int i=0;i<8;++i)
    {
      const auto a=manager.GetTerrainResidencySourceSnapshot();const auto b=streamer.GetTerrainColumnAdmissionSourceSnapshot();
      Require(manager.IsTerrainResidencySourceCurrent(a)&&streamer.IsTerrainColumnAdmissionSourceCurrent(b)&&
        streamer.GetTerrainColumnAdmissionLimit()==b.ordinary_threshold&&clock.use_count()==strong,
        "actual read-only source current/no strong lease");
    }
    Require(!observation::State.attempts&&!observation::State.refusals&&!observation::State.live,
            "actual source+threshold reads allocate0 under persistent refusal");}
}
inline int Run(const char *path)
{
  if(std::filesystem::exists(path))return 2;Json report={{"schema","terrain-residency-source-n09.v1"},
    {"boundary_checks",Json::array()},{"cases",Json::array()},{"whole_N_qualified",false}};int code=1;
  try
  {
    UBlockRegistry registry(nullptr);UBlockWorld boundaryWorld;Mixed(boundaryWorld,registry);
    auto &boundaryManager=boundaryWorld.GetChunkManager();UChunkStreamer boundaryStreamer(boundaryWorld,registry,1,0,319,-64);
    boundaryStreamer.SetKeepPrefetchMargin(1);boundaryStreamer.SetRenderDistance(2);boundaryStreamer.SetRequiredDataDomain({-20,0,30},1);
    const auto boundary=boundaryManager.GetTerrainResidencySourceSnapshot();const auto admission=boundaryStreamer.GetTerrainColumnAdmissionSourceSnapshot();
    const bool values=MixedValues(boundaryManager);
    const bool actualThreshold=admission.supported&&!admission.overflow&&admission.keep_columns==121&&admission.required_columns==9&&
      admission.ordinary_threshold==130&&boundaryStreamer.GetTerrainColumnAdmissionLimit()==130;
    const bool source=boundary.Complete()&&boundaryManager.IsTerrainResidencySourceCurrent(boundary)&&
      boundary.counts==std::array<size_t,7>{2,2,2,2,1,4,0};
    report["boundary_checks"]={values,actualThreshold,source};report["boundary"]=View(boundary);report["threshold"]=View(admission);
    Require(values&&actualThreshold&&source,"actual resident-terrain source boundary");
    const auto pass=[&](const char *id,Json detail){report["cases"].push_back({{"id",id},{"passed",true},{"detail",std::move(detail)}});};
    pass("N09.01",{{"source",View(boundary)},{"independent_fixture_coordinates",true},{"source_is_global_bound",false}});

    UBlockWorld mutations;Mixed(mutations,registry);auto &manager=mutations.GetChunkManager();
    const auto old=manager.GetTerrainResidencySourceSnapshot();mutations.SetBlock(glm::ivec3(-7,-3,9)*CHUNK_SIZE+glm::ivec3(1),8);
    const auto materialized=manager.GetTerrainResidencySourceSnapshot();
    Require(!manager.IsTerrainResidencySourceCurrent(old)&&manager.IsTerrainResidencySourceCurrent(materialized)&&
      materialized.counts==std::array<size_t,7>{3,1,2,2,2,4,0}&&manager.HasDecodedTerrainSlice({-7,-3,9}),
      "materialized AIR retains one terrain owner and decoded authority");
    manager.RemoveChunk({-7,-3,9});const auto removed=manager.GetTerrainResidencySourceSnapshot();
    Require(!manager.IsTerrainResidencySourceCurrent(materialized)&&removed.counts==std::array<size_t,7>{2,1,1,1,1,3,1},
      "removal retires exact data and field ownership,free-list separate");
    manager.Clear();const auto cleared=manager.GetTerrainResidencySourceSnapshot();
    Require(!manager.IsTerrainResidencySourceCurrent(removed)&&cleared.Complete()&&cleared.counts==std::array<size_t,7>{},"clear exact empty source/new revision");
    pass("N09.02",{{"materialized",View(materialized)},{"removed",View(removed)},{"cleared",View(cleared)}});

    UBlockWorld fields;auto &fieldManager=fields.GetChunkManager();
    fieldManager.EnsureSectionLightField({20,-4,-21});fieldManager.EnsureSectionLightField({20,-3,-21});
    fieldManager.EnsureChunk({30,-4,-31});fieldManager.RemoveChunk({30,-4,-31});const auto separated=fieldManager.GetTerrainResidencySourceSnapshot();
    Require(separated.Complete()&&separated.counts==std::array<size_t,7>{0,0,0,0,0,2,1},"field-only/free-list are not terrain residency or a cap");
    pass("N09.03",View(separated));

    UBlockWorld full;auto &fullManager=full.GetChunkManager();UChunkStreamer fullStreamer(full,registry,1,0,-64,-64);
    fullStreamer.SetKeepPrefetchMargin(0);fullStreamer.SetRenderDistance(1);fullStreamer.SetRequiredDataDomain({0,0,0},0);
    const auto limit=fullStreamer.GetTerrainColumnAdmissionLimit();Require(limit==50,"actual small ordinary threshold");
    for(int i=0;i<static_cast<int>(limit);++i)fullManager.EnsureChunk({100+i,-4,9});
    int calls=0;fullStreamer.SetCallbacks([&](glm::ivec3 column,uint64_t){++calls;
      if(column==glm::ivec3(0))
      {
        // Loaded means a validated whole slice, not a single edited voxel.
        const glm::ivec3 coord(0,-4,0);UChunk disk(coord);disk.SetBlockLocal({0,0,0},8);UBinaryChunkSerializer codec;
        const auto decoded=codec.Deserialize(codec.Serialize(coord,disk).bytes,coord,registry);
        Require(ApplyTerrainSliceLoad(full,coord,&decoded,nullptr,{{0,0,0},11},11,false),"actual entry decoded frame installation");
        return TerrainColumnRead::Loaded;
      }
      return TerrainColumnRead::Absent;},nullptr,nullptr,nullptr);
    UFrameDeadline::Get().BeginFrame(0);fullStreamer.EnsureDataColumns({glm::ivec3(0)},1);
    Require(fullStreamer.IsTerrainColumnAdmissionFull()&&!calls&&fullManager.GetResidentTerrainColumnCount()==limit,"actual cold request held at capacity");
    fullStreamer.EnsureDataColumns({{100,0,9}},1);const auto residentCalls=calls;Require(residentCalls>0,"existing resident retains real load path at capacity");
    fullStreamer.SetRequiredDataDomain({0,0,0},0,true);fullStreamer.EnsureDataColumns({glm::ivec3(0)},1);
    Require(calls>residentCalls&&fullManager.GetResidentTerrainColumnCount()==limit+1&&full.GetBlock({0,-64,0})==8,
      "real required-entry path can exceed ordinary threshold without losing data");
    pass("N09.04",{{"threshold",limit},{"cold_requests_at_capacity",0},{"resident_requests",residentCalls},
      {"required_entry_terrain",fullManager.GetResidentTerrainColumnCount()},{"ordinary_threshold_is_global_bound",false}});

    Json variants=Json::array();
    for(int distance:{1,4,8})
    {
      boundaryStreamer.SetKeepPrefetchMargin(2);boundaryStreamer.SetRenderDistance(distance);
      boundaryStreamer.SetRequiredDataDomain({-31,0,47},2,true);const auto a=boundaryStreamer.GetTerrainColumnAdmissionSourceSnapshot();
      const size_t side=2*(distance+2+1+1)+1;
      Require(a.supported&&a.keep_columns==side*side&&a.required_columns==25&&a.ordinary_threshold==side*side+25&&
        a.entry_reserve&&boundaryStreamer.GetTerrainColumnAdmissionLimit()==a.ordinary_threshold&&boundaryStreamer.IsTerrainColumnAdmissionSourceCurrent(a),
        "real radii and independent signed required center");
      boundaryStreamer.SetRequiredDataDomain({77,0,-99},2,true);const auto moved=boundaryStreamer.GetTerrainColumnAdmissionSourceSnapshot();
      Require(!boundaryStreamer.IsTerrainColumnAdmissionSourceCurrent(a)&&moved.ordinary_threshold==a.ordinary_threshold&&
        moved.required.center==glm::ivec3(77,0,-99),"retarget changes actual source even at same threshold");
      boundaryStreamer.ClearEntryTerrainReserve();Require(!boundaryStreamer.IsTerrainColumnAdmissionSourceCurrent(moved),"entry flag is a source operand");
      variants.push_back(View(a));
    }
    pass("N09.05",variants);

    boundaryStreamer.SetKeepRenderDistance((std::numeric_limits<int>::max)());const auto huge=boundaryStreamer.GetTerrainColumnAdmissionSourceSnapshot();
    Require(huge.overflow&&!huge.supported&&huge.ordinary_threshold==SIZE_MAX&&boundaryStreamer.GetTerrainColumnAdmissionLimit()==SIZE_MAX&&
      !boundaryStreamer.IsTerrainColumnAdmissionSourceCurrent(huge),"actual huge radius rejects numeric proof and retains saturated legacy threshold");
    pass("N09.06",View(huge));boundaryStreamer.SetKeepRenderDistance(8);Queries(boundaryManager,boundaryStreamer);

    UBlockWorld foreign;Require(!foreign.GetChunkManager().IsTerrainResidencySourceCurrent(boundary),"foreign manager rejects source");
    std::optional<UBlockWorld> replacement;replacement.emplace();const auto retired=replacement->GetChunkManager().GetTerrainResidencySourceSnapshot();
    replacement.reset();Require(!retired.Complete()&&retired.clock.expired(),"weak current source cannot retain retired manager payload");
    replacement.emplace();Require(!replacement->GetChunkManager().IsTerrainResidencySourceCurrent(retired),"same-address replacement rejects old weak control");
    auto missing=boundary;missing.covered&=~uint32_t{1};auto duplicate=boundary;duplicate.Add(Cell::GeometryChunks,2);
    Require(!missing.Complete()&&!duplicate.Complete(),"missing/duplicate sources are unknown");
    pass("N09.07",{{"queries",8},{"query_requests",0},{"no_strong_lease",true},{"foreign_mutation_replacement_expiry",true}});
    pass("N09.08",{{"actual_omission_boundary_checked",true},{"original_consumers","REQUIRED_SEPARATE_FRESH_RELEASE_RESULTS"}});
    report["status"]="PASS_SCOPED_N09_RESIDENCY_AND_ADMISSION_SOURCE";report["failures"]=0;code=0;
  }
  catch(const std::exception &error)
  {observation::State.fail_after=SIZE_MAX;report.update({{"status","FAIL"},{"failures",1},{"exception",error.what()}});}
  std::ofstream out(path,std::ios::binary);out<<report.dump(2)<<'\n';out.close();std::cout<<report["status"]<<'\n';return out?code:2;
}
}
