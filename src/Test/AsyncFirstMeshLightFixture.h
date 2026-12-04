#pragma once
#include "Test/Native/ColumnRecordWriterCases.h"
#include <chrono>
#include <thread>

namespace cutum::async_first_mesh_light_fixture
{
using Native=ColumnRecordNativeWriterProbe;
using Json=nlohmann::json;
struct Fixture
{
  Native::Fixture physical;
  LightingMode mode{LightingMode::Flat};
  glm::ivec3 coord{3,-3,0};
  BlockId block{10};
};
inline Json Inspect(Fixture &f)
{
  auto &w=f.physical.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
  const auto *chunk=w.GetBlockWorld().GetChunkManager().GetChunk(f.coord);
  const auto published=cache.GetMeshPublishRevs(f.coord);
  return {{"publication",cache.GetPublishCount(f.coord)},
          {"field_light",chunk?chunk->GetLightFieldRevision():0},
          {"source_geom",mesh.GetChunkMeshRevision(f.coord)},
          {"published_geom",published.geom_rev},{"published_light",published.light_rev},
          {"provisional",cache.HasProvisionalLightPreview(f.coord)},
          {"current",w.HasCurrentChunkSlicePublication(f.coord)},
          {"settled",w.HasCurrentChunkSliceLightSettlement(f.coord)},
          {"drawable",mesh.HasDrawableGreedyMesh(f.coord)},
          {"published_draw",cache.HasPublishedSectionDraw(f.coord)},
          {"dirty",mesh.IsChunkMeshDirty(f.coord)},
          {"inflight",mesh.HasInflightMeshBuild(f.coord)},
          {"data_preserved",w.GetBlockWorld().GetBlock(f.coord*16+glm::ivec3(8,8,8))==f.block},
          {"baked_capture",cache.GetCaptureStore().LightInputsPolicy()==MeshLightInputs::Baked},
          {"actual_flat_pipeline",w.GetLightingPipeline().GetMode()==LightingMode::Flat},
          {"actual_flat_configuration",w.GetBlockWorld().GetLightingConfigurationIdentity()==static_cast<uint64_t>(LightingMode::Flat)}};
}
inline void Configure(Fixture &f,const std::string &kind)
{
  Native::Require(kind=="flat-cross"||kind=="flat-greedy"||kind=="full-cross","finite async first-mesh case");
  f.mode=kind=="full-cross"?LightingMode::Full:LightingMode::Flat;f.block=kind=="flat-greedy"?8:10;
  Native::Configure(f.physical,LightingMode::Flat);
  Native::Require(Native::Finish(f.physical)["complete"],"real baseline predecessor");
  auto &w=f.physical.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
  auto defs=w.GetBlockRegistry().GetDefinitionsShared();const auto old=defs->GetCatalogSnapshot();
  auto blocks=old->ById;auto names=old->NameToId;BlockDefinition plant;plant.Name="async_cross";
  plant.Physics=BlockPhysicsProfile::Solid();plant.Physics.Movement.Occupancy=0.0f;plant.Render.Style=BlockRenderStyle::Cross;
  blocks[10]=plant;names[plant.Name]=10;defs->ReplaceAll(std::move(blocks),std::move(names));
  auto settings=cache.GetRenderSettings();settings.Lighting=f.mode;settings.LightingModeExplicit=true;
  settings.AsyncMeshing=true;settings.GpuPackedMeshing=false;w.SetRenderSettings(settings);
  Native::Require(w.GetLightingPipeline().GetMode()==f.mode&&w.GetBlockWorld().GetLightingConfigurationIdentity()==static_cast<uint64_t>(f.mode),"actual requested pipeline and configuration");
  cache.SetRenderDistanceChunks(4);cache.SetMeshRebuildFocus(f.coord,4);
  w.GetBlockWorld().SetBlock(f.coord*16+glm::ivec3(8,8,8),f.block);
  const auto *chunk=w.GetBlockWorld().GetChunkManager().GetChunk(f.coord);
  Native::Require(chunk&&chunk->GetLightFieldRevision()==0&&!w.HasCurrentChunkSliceLightSettlement(f.coord)&&cache.GetPublishCount(f.coord)==0,"actual late section has no field settlement or predecessor publication");
  cache.MarkDirtyPriority(f.coord,MeshRevisionBumpReason::PriorityWorldCoreRepair);
  int32_t index=-1,size=0;Native::Require(cache.GetDirtyQueueTrace(f.coord,index,size)==1,"actual FirstMesh owner");
}
inline Json Pump(Fixture &f,uint32_t previous)
{
  using Clock=std::chrono::steady_clock;
  const auto start=Clock::now();size_t ticks=0;bool published=false;auto &w=f.physical.world;
  while(ticks<2048&&Clock::now()-start<std::chrono::milliseconds(5000))
  {
    UFrameDeadline::Get().BeginFrame(50);
    w.GetMeshService().RebuildDirtyChunksWithStats(w.GetBlockWorld(),w.GetBlockRegistry(),4,4,false,0,0.0,false);
    ++ticks;
    if(w.GetMeshService().GetCache().GetPublishCount(f.coord)>previous){published=true;break;}
    // Keep the registered count/wall limits, but give the actual worker a
    // scheduling interval. Only its observed publication completes the pump.
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return {{"ticks",ticks},{"elapsed_ms",std::chrono::duration<double,std::milli>(Clock::now()-start).count()},
          {"publication_observed",published},{"actual",Inspect(f)}};
}
inline void CalculateFull(Fixture &f)
{
  auto &w=f.physical.world;const auto catalog=w.GetBlockRegistry().GetDefinitionsCatalogSnapshot();
  RelightJobSpec spec;spec.min_world_y=-48;spec.max_world_y=-33;
  auto snapshot=UChunkRelightSnapshot::CaptureSections(w.GetBlockWorld(),spec,{f.coord});snapshot.SetInputCatalog(catalog);
  const auto result=snapshot.Compute(w.GetBlockRegistry());
  Native::Require(result.inputs_complete&&result.chunks.size()==1,"actual complete Full target calculation");
  InstallComputedLight(w.GetBlockWorld(),result.chunks.front(),true,true);
  Native::Require(w.GetBlockWorld().RecordLightCalculation(result,catalog)==1,"actual Full calculation certificate");
  w.NoteChunkSliceLightCalculationSettled(f.coord);
  Native::Require(w.HasCurrentChunkSliceLightSettlement(f.coord),"actual current Full settlement");
  w.GetMeshService().GetCache().MarkDirtyPriority(f.coord,MeshRevisionBumpReason::PriorityWorldCoreRepair);
}
inline Json Run(const std::string &kind)
{
  Json out={{"schema","async-first-mesh-light.v1"},{"status","FAIL"},{"case",kind},{"B03_complete",false}};
  try
  {
    Native::Deadline deadline;Fixture f;Configure(f,kind);out["before"]=Inspect(f);out["initial"]=Pump(f,0);
    const auto &initial=out["initial"]["actual"];
    Native::Require(out["initial"]["publication_observed"]&&initial["baked_capture"]&&initial["data_preserved"]&&initial["published_draw"],"actual async baked publication and retained draw/data");
    if(f.mode==LightingMode::Flat)
      Native::Require(initial["actual_flat_pipeline"]&&initial["actual_flat_configuration"]&&initial["field_light"]==0&&!initial["settled"]&&!initial["provisional"]&&initial["current"],"actual Flat async first publication current without Full settlement");
    else
    {
      Native::Require(!initial["actual_flat_pipeline"]&&!initial["actual_flat_configuration"]&&initial["field_light"]==0&&!initial["settled"]&&initial["provisional"]&&!initial["current"],"uncomputed Full publication remains preliminary");
      const auto count=initial["publication"].get<uint32_t>();CalculateFull(f);out["successor"]=Pump(f,count);const auto &after=out["successor"]["actual"];
      Native::Require(out["successor"]["publication_observed"]&&after["settled"]&&!after["provisional"]&&after["current"]&&after["data_preserved"]&&after["published_draw"],"only actual Full calculation makes the successor current");
    }
    const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
    out["status"]="PASS_FOCUSED_ASYNC_FIRST_MESH_LIGHT_REQUIRES_NATIVE_AND_FULL_B03";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
