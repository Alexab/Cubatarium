#pragma once
#include "World/Core/World.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Lighting/IULightingPipeline.h"
#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Lighting/RelightResultInstall.h"
#include "Render/Lighting/SectionRenderLightBindings.h"
#include "Render/Backend/RenderBackendCaps.h"
#include "Core/FrameDeadline.h"
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace cutum
{
// Shared physical setup/operation/consumer for GL allocation-prefix tests and
// the opt-in canonical application probe. No allocator hook lives here.
struct ColumnRecordNativeWriterProbe
{
  using Json=nlohmann::json;
  static void Require(bool okay,const char *message){if(!okay)throw std::runtime_error(message);}
  struct Deadline
  {
    UFrameDeadline saved=UFrameDeadline::Get();
    Deadline(){UFrameDeadline::Get().BeginFrame(5000);}
    ~Deadline(){UFrameDeadline::Get()=saved;}
  };
  struct Fixture
  {
    SectionRenderLightBindings bindings;
    UWorld world{nullptr,nullptr};
    LightingMode mode{LightingMode::Full};
    const glm::ivec3 coord{0,-3,0};
    uint64_t publication{},published_light{},current_light{};
    std::weak_ptr<SectionRenderLightBinding> predecessor;
  };
  static void Settle(Fixture &f)
  {
    auto &w=f.world;
    if(f.mode==LightingMode::Flat)w.GetLightingPipeline().FillAllLoadedChunks(w.BlockWorld);
    else
    {
      RelightJobSpec spec;spec.min_world_y=-48;spec.max_world_y=-33;
      auto snapshot=UChunkRelightSnapshot::CaptureSections(w.BlockWorld,spec,{f.coord});
      snapshot.SetInputCatalog(w.BlockRegistry->GetDefinitionsCatalogSnapshot());
      const auto result=snapshot.Compute(*w.BlockRegistry);
      Require(result.inputs_complete&&result.chunks.size()==1,"B03 physical full field computation");
      InstallComputedLight(w.BlockWorld,result.chunks.front(),true,true);
      Require(w.BlockWorld.RecordLightCalculation(result,w.BlockRegistry->GetDefinitionsCatalogSnapshot())==1,"B03 actual full field certificate");
    }
    w.NoteChunkSliceLightCalculationSettled(f.coord);
    Require(w.HasCurrentChunkSliceLightSettlement(f.coord),"B03 actual current light settlement");
  }
  static void Configure(Fixture &f,LightingMode mode)
  {
    f.mode=mode;auto &w=f.world;
    w.ProceduralTemplate.MinHeight=-48;w.ProceduralTemplate.MaxHeight=-33;w.ProceduralTemplate.SeaLevel=-40;
    w.BlockWorld.SetVerticalProfile({-48,-33,-40});w.SetSpawnPoint({8,-40,8});
    auto defs=std::make_shared<UBlockDefinitionStorage>();BlockDefinition stone;stone.Name="stone";stone.Physics=BlockPhysicsProfile::Solid();
    defs->ReplaceAll({{8,stone}},{{"stone",8}});w.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,defs);
    w.BlockWorld.SetFluidDefinitions(defs.get());w.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
    RenderSettings settings;settings.Lighting=mode;settings.LightingModeExplicit=true;settings.AsyncMeshing=false;settings.GpuPackedMeshing=false;settings.FrustumCulling=false;
    w.SetRenderSettings(settings);Require(w.GetLightingPipeline().GetMode()==mode,"B03 actual requested pipeline factory");
    for(int x=0;x<16;++x)for(int z=0;z<16;++z)w.BlockWorld.SetBlock({x,-48,z},8);
    Settle(f);auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
    if(mode==LightingMode::Full)
    {
      const auto light=w.BlockWorld.CaptureRenderLightSnapshot(f.coord);
      Require(light&&f.bindings.BeginWorld(cache.GetCaptureStore().WorldEpoch(),light->GeometryInputs().world_geometry_identity,16,8u*SectionLightVolume::CellCount,8),"B03 actual GPU light binding owner");
      cache.SetPrepareRenderLightFn([&f](uint64_t epoch,const SectionGeometryRenderInputs &geometry,const SectionRenderLightSnapshot &light){return f.bindings.Prepare(epoch,geometry,light);});
    }
    mesh.RebuildChunkImmediate(w.BlockWorld,*w.BlockRegistry,f.coord);
    Require(mesh.HasDrawableGreedyMesh(f.coord)&&cache.GetPublishCount(f.coord)>0&&!mesh.IsChunkMeshDirty(f.coord),"B03 real initial drawable publication without queued work");
    f.publication=cache.GetPublishCount(f.coord);f.published_light=cache.GetMeshPublishRevs(f.coord).light_rev;
    f.predecessor=cache.GetPublishedRenderLightBinding(f.coord);
    if(mode==LightingMode::Full)Require(!f.predecessor.expired(),"B03 real retained light binding without fixture strong pin");
    w.BlockWorld.SetBlock({8,-40,8},8);Settle(f);
    f.current_light=w.BlockWorld.GetChunkManager().GetChunk(f.coord)->GetLightFieldRevision();
    Require(w.ColumnRecords.Size()==0&&!mesh.IsChunkMeshDirty(f.coord),"B03 actual cold record and unqueued repair precondition");
    Require(mode==LightingMode::Full?f.current_light>f.published_light:f.current_light==f.published_light,"B03 real Full debt or Flat no-light-debt disposition");
  }
  static bool Operation(Fixture &f){return f.world.QueueSettledDrawGateMeshRepair(f.coord);}
  static Json Inspect(Fixture &f,bool result)
  {
    auto &w=f.world;auto &cache=w.GetMeshService().GetCache();const auto *record=w.ColumnRecords.Find({0,0});
    const auto source=w.ColumnRecords.ReadBirthSource();const auto &origin=source.producer.View();
    const auto old=f.predecessor.lock();const auto current=cache.GetPublishedRenderLightBinding(f.coord);
    const bool binding_kept=f.mode==LightingMode::Flat||(old&&current&&old->IsLive()&&!f.predecessor.owner_before(current)&&!current.owner_before(f.predecessor));
    const bool data_kept=w.BlockWorld.GetBlock({8,-48,8})==8&&w.BlockWorld.GetBlock({8,-40,8})==8&&w.BlockWorld.GetChunkManager().GetChunk(f.coord)->GetLightFieldRevision()==f.current_light;
    const bool predecessor_kept=binding_kept&&cache.GetPublishCount(f.coord)==f.publication&&w.GetMeshService().HasDrawableGreedyMesh(f.coord);
    const auto retry=w.SettledDrawGateMeshRepairRetries.find(f.coord);
    const bool marker=retry!=w.SettledDrawGateMeshRepairRetries.end();
    const auto retry_attempts=marker?retry->second.attempts:0;
    const uint64_t next_retry_epoch=marker?retry->second.next_retry_epoch:0;
    const bool backoff_ready=marker&&retry_attempts>=1&&retry_attempts<=8&&next_retry_epoch>w.StreamingFrameEpoch;
    const bool provenance=source.last_producer_valid&&source.ProducerAttemptsUpper().has_value()&&origin.kind==ColumnRecordProducerKind::WorldSettledRepair&&origin.world==&w&&origin.owner==&w.GetMeshService()&&origin.input==w.BlockWorld.GetChunkManager().GetChunk(f.coord)&&origin.position==f.coord&&origin.light_revision==f.current_light&&origin.protocol==f.current_light;
    const bool record_ready=record&&record->visual==ColumnVisualState::NeedRemesh&&record->visual_obligation==VisualObligation::GeomRepair&&record->emerge==ColumnEmergeState::Meshing&&w.GetColumnEmergeState({0,0,0})==ColumnEmergeState::Meshing;
    const bool complete=f.mode==LightingMode::Full?(result&&marker&&backoff_ready&&w.GetMeshService().IsChunkMeshDirty(f.coord)&&record_ready&&provenance):(!result&&!marker&&!record&&source.AttemptsUpper()==0);
    return {{"complete",complete&&data_kept&&predecessor_kept},{"data_preserved",data_kept},{"predecessor_preserved",predecessor_kept},{"returned",result},{"record_present",record!=nullptr},{"record_ready",record_ready},{"retry_marker",marker},{"retry_attempts",retry_attempts},{"next_retry_epoch",next_retry_epoch},{"backoff_ready",backoff_ready},{"dirty",w.GetMeshService().IsChunkMeshDirty(f.coord)},{"actual_provenance",provenance},{"producer_kind",static_cast<unsigned>(origin.kind)},{"publication",cache.GetPublishCount(f.coord)},{"published_light",f.published_light},{"current_light",f.current_light}};
  }
  static Json Finish(Fixture &f)
  {
    auto &w=f.world;auto &cache=w.GetMeshService().GetCache();
    w.GetMeshService().RebuildChunkImmediate(w.BlockWorld,*w.BlockRegistry,f.coord);
    const bool current=w.HasCurrentChunkSlicePublication(f.coord);
    const bool retry=w.QueueSettledDrawGateMeshRepair(f.coord);
    const bool complete=current&&cache.GetPublishCount(f.coord)>f.publication&&!retry&&w.SettledDrawGateMeshRepairRetries.empty()&&w.GetMeshService().HasDrawableGreedyMesh(f.coord);
    return {{"complete",complete},{"current_physical_publication",current},{"publication",cache.GetPublishCount(f.coord)},{"published_light",cache.GetMeshPublishRevs(f.coord).light_rev},{"current_light",f.current_light},{"retry_marker_retired",w.SettledDrawGateMeshRepairRetries.empty()}};
  }
  static Json NativeSettled(LightingMode mode)
  {
    Json out={{"schema","b03-actual-settled-native-case.v1"},{"status","FAIL"},{"profile",mode==LightingMode::Full?"full":"flat"},{"C03_complete",false},{"B03_complete",false}};
    try
    {
      Deadline deadline;Fixture f;Configure(f,mode);const bool result=Operation(f);out["admission"]=Inspect(f,result);
      Require(out["admission"]["complete"],"B03 actual settled repair admission");
      const auto before=f.world.ColumnRecords.ReadBirthSource();const bool repeated=Operation(f);out["repeat"]=Inspect(f,repeated);
      Require(out["repeat"]["complete"]&&f.world.ColumnRecords.ReadBirthSource().Same(before),"B03 equivalent-key repair does not declare another record");
      out["consumer"]=Finish(f);Require(out["consumer"]["complete"],"B03 actual current successor consumes settled repair");
      const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
      out["status"]="PASS_FOCUSED_SETTLED_PHYSICAL_BRANCH_REQUIRES_FULL_B03_MATRIX";
    }
    catch(const std::exception &error){out["exception"]=error.what();}
    return out;
  }
};
}
