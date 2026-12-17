#pragma once
#include "Test/Native/ColumnRecordWriterCases.h"

namespace cutum::sync_baked_revision_domain_fixture
{
using Native=ColumnRecordNativeWriterProbe;using Json=nlohmann::json;
inline Json Run(const std::string &profile)
{
  Json out={{"schema","b05-real-synchronous-baked-revision-domain.v1"},{"status","FAIL"},{"profile",profile},
    {"B05_complete",false},{"C04_complete",false},{"B03_complete",false}};
  try
  {
    Native::Require(profile=="full"||profile=="flat","finite synchronous revision domain profile");
    Native::Deadline deadline;Native::Enclosure f;Json physical;
    Native::ConfigureEnclosure(f,"relit-dark",profile=="full"?LightingMode::Full:LightingMode::Flat,physical);
    auto &w=f.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();const auto coord=f.coord;
    const auto *chunk=w.GetBlockWorld().GetChunkManager().GetChunk(coord);
    const auto content=chunk->GetContentRevision(),light=chunk->GetLightFieldRevision();
    const auto view=[&]{const auto published=cache.GetMeshPublishRevs(coord);return Json{
      {"registry_geom",mesh.GetChunkMeshRevision(coord)},{"published_geom",published.geom_rev},{"published_light",published.light_rev},
      {"actual_light",chunk->GetLightFieldRevision()},{"content_revision",chunk->GetContentRevision()},
      {"publication",cache.GetPublishCount(coord)},{"current",w.HasCurrentChunkSlicePublication(coord)},
      {"cached_inputs_current",cache.IsPublishedMeshCurrentForInputs(coord,w.GetBlockWorld())},{"dirty",mesh.IsChunkMeshDirty(coord)}};};
    const auto initial=view();out["actual_initial_publication"]=initial;out["physical_setup"]=physical;
    Native::Require(initial["registry_geom"]!=0&&initial["registry_geom"]==initial["published_geom"]&&initial["current"]&&
      initial["cached_inputs_current"],"cold real synchronous publication binds nonzero actual registry generation");
    Json admissions=Json::array(),intermediate=Json::array();
    for(int n=0;n<4;++n)
    {
      mesh.MarkTerrainChunkMeshDirtySeamed({0,0,0},-64,-17,false,MeshRevisionBumpReason::PersistenceTerrainLoad);
      admissions.push_back(view());
      if(n<3)
      {
        mesh.RebuildChunkImmediate(w.GetBlockWorld(),w.GetBlockRegistry(),coord);const auto published=view();intermediate.push_back(published);
        Native::Require(published["current"]&&published["published_geom"]==published["registry_geom"],"each real intermediate publication uses its current work generation");
      }
    }
    out["actual_dirty_admissions"]=admissions;
    out["actual_intermediate_publications"]=intermediate;
    const auto dirty=view();out["after_four_actual_dirty_admissions"]=dirty;
    Native::Require(dirty["registry_geom"].get<uint64_t>()>=initial["registry_geom"].get<uint64_t>()+4&&
      dirty["published_geom"]==intermediate.back()["published_geom"]&&
      dirty["published_geom"].get<uint64_t>()<dirty["registry_geom"].get<uint64_t>()&&!bool(dirty["current"])&&
      chunk->GetContentRevision()==content&&chunk->GetLightFieldRevision()==light,
      "actual mesh work advances independently from unchanged voxel/light content");
    mesh.RebuildChunkImmediate(w.GetBlockWorld(),w.GetBlockRegistry(),coord);const auto final=view();out["after_actual_rebuild"]=final;
    Native::Require(final["published_geom"]==final["registry_geom"]&&final["registry_geom"].get<uint64_t>()>=dirty["registry_geom"].get<uint64_t>()&&
      final["current"]&&final["cached_inputs_current"]&&!bool(final["dirty"])&&
      final["publication"].get<uint64_t>()>initial["publication"].get<uint64_t>()&&
      chunk->GetContentRevision()==content&&chunk->GetLightFieldRevision()==light&&w.GetBlockWorld().GetBlock({8,-40,8})==8,
      "actual synchronous publication consumes current work generation with unchanged real geometry/light");
    out["status"]="PASS_SCOPED_REAL_SYNC_REVISION_DOMAIN_REQUIRES_CURRENT_C04_AND_FULL_B05";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
