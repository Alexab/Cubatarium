#pragma once
#include "World/Core/World.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Lighting/IULightingPipeline.h"
#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Lighting/RelightResultInstall.h"
#include "World/Persistence/WorldPersistence.h"
#include "World/Streaming/WorldStreaming.h"
#include "Render/Lighting/SectionRenderLightBindings.h"
#include "Render/Backend/RenderBackendCaps.h"
#include "Core/FrameDeadline.h"
#include <nlohmann/json.hpp>
#include <array>
#include <cstring>
#include <filesystem>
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
  struct Enclosure : Fixture
  {
    std::string kind;
    bool roof_open{};
    int census{};
    const void *vertices{},*indices{};
    uint64_t predecessor_digest{};
    ColumnRecordBirthSource admission_birth;
    Json physical_setup;
  };
  static uint64_t EnclosureMeshDigest(const Enclosure &f)
  {
    uint64_t digest=14695981039346656037ull;
    const auto mix=[&](uint32_t bits){for(unsigned n=0;n<4;++n){digest^=(bits>>(n*8))&255u;digest*=1099511628211ull;}};
    if(const auto *batches=f.world.GetMeshService().GetCache().DebugGetChunkBatches(f.coord))for(const auto &batch:*batches)
    {
      mix(batch.blockId);mix(static_cast<uint32_t>(batch.vertices.size()));mix(static_cast<uint32_t>(batch.indices.size()));
      for(const auto &v:batch.vertices)for(float value:{v.px,v.py,v.pz,v.faceIndex,v.u,v.v,v.skyLight,v.blockLight,v.wetness,v.lightPreview})
      {uint32_t bits{};std::memcpy(&bits,&value,sizeof(bits));mix(bits);}
      for(uint32_t index:batch.indices)mix(index);
    }
    return digest;
  }
  static void ComputeEnclosure(Enclosure &f)
  {
    auto &w=f.world;
    if(f.mode==LightingMode::Flat)w.GetLightingPipeline().FillAllLoadedChunks(w.BlockWorld);
    else
    {
      RelightJobSpec spec;spec.min_world_y=-64;spec.max_world_y=-17;
      auto snapshot=UChunkRelightSnapshot::CaptureSections(w.BlockWorld,spec,{{0,-4,0},f.coord,{0,-2,0}});
      snapshot.SetInputCatalog(w.BlockRegistry->GetDefinitionsCatalogSnapshot());
      const auto result=snapshot.Compute(*w.BlockRegistry);
      Require(result.inputs_complete&&result.chunks.size()==3,"B03 physical enclosure field computation");
      for(const auto &chunk:result.chunks)InstallComputedLight(w.BlockWorld,chunk,true,true);
      Require(w.BlockWorld.RecordLightCalculation(result,w.BlockRegistry->GetDefinitionsCatalogSnapshot())==3,"B03 actual enclosure field certificates");
    }
    for(int cy=-4;cy<=-2;++cy)
    {
      w.NoteChunkSliceLightCalculationSettled({0,cy,0});
      Require(w.HasCurrentChunkSliceLightSettlement({0,cy,0}),"B03 actual enclosure settlement");
    }
    f.current_light=w.BlockWorld.GetChunkManager().GetChunk(f.coord)->GetLightFieldRevision();
  }
  static void OpenEnclosureRoof(Enclosure &f,bool pending_before_compute=false)
  {
    for(int y=-32;y<=-17;++y)f.world.BlockWorld.SetBlock({8,y,8},0);
    f.roof_open=true;
    if(pending_before_compute)f.world.NotePendingLightBeforeMesh({0,0,0},-48,-33,"B03 actual opened enclosure light debt");
    ComputeEnclosure(f);
  }
  static void ConfigureEnclosure(Enclosure &f,const std::string &kind,LightingMode mode,Json &observations)
  {
    Require(kind=="focus"||kind=="relit-dark"||kind=="relit-bright","B03 finite enclosure case");
    f.kind=kind;f.mode=mode;auto &w=f.world;
    w.ProceduralTemplate.MinHeight=-64;w.ProceduralTemplate.MaxHeight=-17;w.ProceduralTemplate.SeaLevel=-40;
    w.BlockWorld.SetVerticalProfile({-64,-17,-40});w.SetSpawnPoint({8,-40,8});
    auto defs=std::make_shared<UBlockDefinitionStorage>();BlockDefinition stone;stone.Name="stone";stone.Physics=BlockPhysicsProfile::Solid();
    defs->ReplaceAll({{8,stone}},{{"stone",8}});w.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,defs);
    w.BlockWorld.SetFluidDefinitions(defs.get());w.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
    RenderSettings settings;settings.Lighting=mode;settings.LightingModeExplicit=true;settings.AsyncMeshing=false;settings.GpuPackedMeshing=false;settings.FrustumCulling=false;
    w.SetRenderSettings(settings);Require(w.GetLightingPipeline().GetMode()==mode,"B03 actual enclosure pipeline factory");
    const std::array<glm::ivec3,6> walls{{{-1,-3,0},{1,-3,0},{0,-4,0},{0,-2,0},{0,-3,-1},{0,-3,1}}};
    for(const auto &section:walls)for(int y=0;y<16;++y)for(int z=0;z<16;++z)for(int x=0;x<16;++x)
      w.BlockWorld.SetBlock(section*16+glm::ivec3(x,y,z),8);
    w.BlockWorld.SetBlock({8,-40,8},8);
    if(kind=="relit-bright")OpenEnclosureRoof(f);else ComputeEnclosure(f);
    auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
    // Keep the actual new service's baked/bootstrap policy. G01/G02 cover the
    // separate physical-field owner;neutral field vertices cannot witness a
    // baked dark predecessor.
    if(kind=="focus")mesh.RebuildChunkImmediate(w.BlockWorld,*w.BlockRegistry,f.coord);
    else for(int cy=-4;cy<=-2;++cy)mesh.RebuildChunkImmediate(w.BlockWorld,*w.BlockRegistry,{0,cy,0});
    UChunkMeshCache::LitApplyMeshProbe probe{};mesh.FillLitApplyMeshProbe(f.coord,probe);
    f.physical_setup={{"has_drawable",probe.has_drawable},{"fully_dark",probe.fully_dark},{"has_lit_face",mesh.ChunkHasLitDrawableFace(f.coord)},{"field",f.current_light},{"roof_open",f.roof_open},
      {"baked_capture",cache.GetCaptureStore().LightInputsPolicy()==MeshLightInputs::Baked},{"private_field_binding",bool(cache.GetPublishedRenderLightBinding(f.coord))},
      {"physical_sky_above_block",w.BlockWorld.GetChunkManager().GetChunk(f.coord)->GetSkyLightLocal({8,9,8})}};
    observations=f.physical_setup;
    Require(probe.has_drawable&&!probe.is_dirty,"B03 real enclosure initial drawable");
    Require((mode==LightingMode::Full&&kind!="relit-bright")?probe.fully_dark:(!probe.fully_dark&&mesh.ChunkHasLitDrawableFace(f.coord)),"B03 actual dark or bright physical enclosure");
    f.publication=cache.GetPublishCount(f.coord);f.published_light=cache.GetMeshPublishRevs(f.coord).light_rev;
    const auto *batches=cache.DebugGetChunkBatches(f.coord);
    Require(batches&&!batches->empty()&&!batches->front().vertices.empty()&&!batches->front().indices.empty(),"B03 actual baked predecessor storage");
    f.vertices=batches->front().vertices.data();f.indices=batches->front().indices.data();f.predecessor_digest=EnclosureMeshDigest(f);
    if(kind=="focus")
    {
      OpenEnclosureRoof(f,mode==LightingMode::Full);
      const bool stale=mesh.ChunkHasStaleDarkFaces(f.coord,w.BlockWorld);
      f.physical_setup["stale_after_opening"]=stale;
      Require(mode==LightingMode::Full?stale:!stale,"B03 actual opening stale-dark witness");
      f.census=w.CountUnfinishedVisualNear({0,0,0},0);f.physical_setup["unfinished_census"]=f.census;
      f.physical_setup["actual_pending_light"]=w.IsPendingLightBeforeMesh({0,0});
      f.physical_setup["upstream_record_present"]=w.ColumnRecords.Find({0,0})!=nullptr;
    }
    observations=f.physical_setup;
    f.admission_birth=w.ColumnRecords.ReadBirthSource();
    Require(w.ColumnRecords.Size()==(kind=="focus"&&mode==LightingMode::Full?1:0)&&!mesh.IsChunkMeshDirty(f.coord),"B03 real enclosure record prerequisite");
    if(kind=="focus"&&mode==LightingMode::Full)Require(f.census>0&&w.IsPendingLightBeforeMesh({0,0}),"B03 actual pending/missing-sibling focus admission prerequisite");
  }
  static UWorldPersistence &Persistence(UWorld &world)
  {return *world.Persistence;}
  static void EnableFixturePersistence(Enclosure &f,const std::filesystem::path &root)
  {
    auto &w=f.world;
    Require(std::filesystem::create_directories(root),"fresh owned physical IO fixture directory");
    w.ProceduralTemplate.AsyncChunkIo=true;
    w.Persistence->SetChunkWriteFormat(ChunkWriteFormat::Binary);
    w.Persistence->SetWorldFolderPath(root.string());
    w.Streaming->EnsureStreamer(w.BlockWorld,*w.BlockRegistry,0,w.ProceduralTemplate);
    Require(w.Streaming->GetStreamer()!=nullptr,"actual trusted-load streamer prerequisite");
  }
  static ColumnRecordProducerKind EnclosureOrigin(const Enclosure &f)
  {
    return f.kind=="focus"?ColumnRecordProducerKind::WorldFocusRepair:
      (f.mode==LightingMode::Full&&f.kind=="relit-dark"?ColumnRecordProducerKind::RelitSnapshot:ColumnRecordProducerKind::RelitTerminal);
  }
  static glm::ivec3 EnclosureSourcePosition(const Enclosure &f)
  {return EnclosureOrigin(f)==ColumnRecordProducerKind::RelitTerminal?glm::ivec3(0):f.coord;}
  static int EnclosureOperation(Enclosure &f)
  {
    if(f.kind=="focus")return f.world.AdmitUnfinishedVisualDemand(1);
    f.world.MarkRelitChunksForMesh({f.coord},true,{{0,0}},false,true,true);return 1;
  }
  static void NotifyEnclosure(Enclosure &f,bool finalize,bool primary_only,bool visible)
  {
    f.world.MarkRelitChunksForMesh({f.coord},true,{{0,0}},finalize,primary_only,visible);
  }
  static void NotifyCalculatedColumn(UWorld &world,glm::ivec3 coord)
  {
    world.MarkRelitChunksForMesh({coord},true,{{coord.x,coord.z}},true,true,true);
  }
  static Json InspectEnclosure(Enclosure &f,int returned)
  {
    auto &w=f.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
    const auto *record=w.ColumnRecords.Find({0,0});const auto source=w.ColumnRecords.ReadBirthSource();const auto &origin=source.producer.View();
    const auto *batches=cache.DebugGetChunkBatches(f.coord);
    const bool storage_kept=batches&&!batches->empty()&&batches->front().vertices.data()==f.vertices&&batches->front().indices.data()==f.indices&&EnclosureMeshDigest(f)==f.predecessor_digest;
    const bool predecessor=storage_kept&&cache.GetPublishCount(f.coord)==f.publication&&mesh.HasDrawableGreedyMesh(f.coord);
    const bool data=w.BlockWorld.GetBlock({8,-40,8})==8&&w.BlockWorld.GetBlock({8,-24,8})==(f.roof_open?0:8)&&w.BlockWorld.GetChunkManager().GetChunk(f.coord)->GetLightFieldRevision()==f.current_light;
    const uint64_t source_light=EnclosureOrigin(f)==ColumnRecordProducerKind::RelitTerminal?0:f.current_light;
    const bool provenance=source.last_producer_valid&&source.ProducerAttemptsUpper().has_value()&&origin.kind==EnclosureOrigin(f)&&origin.world==&w&&origin.owner==&mesh&&origin.input&&origin.position==EnclosureSourcePosition(f)&&origin.light_revision==source_light;
    const bool focus=f.kind=="focus";const bool birth_unchanged=source.Same(f.admission_birth);
    const bool complete=focus?(f.mode==LightingMode::Full?(record&&birth_unchanged&&record->visual_obligation==VisualObligation::LightRepair&&record->visual_attempt_id>0&&mesh.IsChunkMeshDirty(f.coord)):(!record&&source.AttemptsUpper()==0)):(record&&provenance&&source.AttemptsUpper().value_or(0)>=1&&source.live_nodes==1&&w.PhysicsTelemetryData.MarkRelitInvokedN>0);
    return {{"complete",complete&&data&&predecessor},{"data_preserved",data},{"predecessor_preserved",predecessor},{"returned",returned},{"record_present",record!=nullptr},{"actual_provenance",provenance},{"existing_birth_unchanged",birth_unchanged},{"producer_kind",static_cast<unsigned>(origin.kind)},{"source_position",{origin.position.x,origin.position.y,origin.position.z}},{"source_light_revision",origin.light_revision},{"declarations",source.AttemptsUpper().value_or(UINT64_MAX)},{"dirty",mesh.IsChunkMeshDirty(f.coord)},{"legal_dark",record&&record->legal_dark_settled},{"visual_obligation",record?static_cast<unsigned>(record->visual_obligation):0},{"publication",cache.GetPublishCount(f.coord)},{"published_light",f.published_light},{"current_light",f.current_light}};
  }
  static Json FinishEnclosure(Enclosure &f)
  {
    auto &w=f.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();Json out;
    if(f.kind=="relit-dark")
    {
      w.SetColumnEmergeState({0,0,0},ColumnEmergeState::Lighting);EnclosureOperation(f);
      const auto *record=w.ColumnRecords.Find({0,0});out["closed_legal_dark"]=record&&record->legal_dark_settled&&record->visual_obligation==VisualObligation::LegalDark;
      if(f.mode==LightingMode::Full)Require(out["closed_legal_dark"],"B03 actual enclosed LegalDark terminal");
    }
    if(!f.roof_open)OpenEnclosureRoof(f);
    else if(f.kind=="relit-bright"){w.BlockWorld.SetBlock({9,-40,8},8);ComputeEnclosure(f);}
    if(f.kind!="focus")EnclosureOperation(f);
    for(int cy=-4;cy<=-2;++cy)mesh.RebuildChunkImmediate(w.BlockWorld,*w.BlockRegistry,{0,cy,0});
    const bool current=w.HasCurrentChunkSlicePublication(f.coord);
    out["complete"]=current&&cache.GetPublishCount(f.coord)>f.publication&&mesh.HasDrawableGreedyMesh(f.coord)&&!mesh.ChunkHasStaleDarkFaces(f.coord,w.BlockWorld);
    out["current_physical_publication"]=current;out["publication"]=cache.GetPublishCount(f.coord);out["published_light"]=cache.GetMeshPublishRevs(f.coord).light_rev;out["current_light"]=f.current_light;
    return out;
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
