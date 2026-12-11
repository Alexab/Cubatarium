#pragma once
#include "Test/Native/ColumnRecordWriterCases.h"
#include "World/Streaming/WorldStreaming.h"
#include "World/Streaming/ChunkEmergeCoordinator.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "Render/Mesh/GpuMeshPipeline.h"
#include <chrono>

namespace cutum
{
// The same physical operation is used by isolated allocation tests and the
// opt-in application probe. No allocator hook or replacement callback here.
struct CoordinatorPhysicalWriterProbe
{
  using Native=ColumnRecordNativeWriterProbe;
  using Json=Native::Json;
  static Json PendingGpuLayout()
  {
    struct Original
    {
      glm::ivec3 coord{0};uint64_t sourceRevision{};ChunkMeshSnapshot snapshot;
      std::unique_ptr<UPipelineCreditGuard> resultCredit,gpuCredit;
      std::shared_ptr<const BlockDefinitionCatalog> inputCatalog;
      std::unordered_map<BlockId,std::vector<CrossInstanceGpu>> crossCenters;
      UChunkMeshCache::PendingGpuApply::Phase phase{};
      std::chrono::steady_clock::time_point queuedAt{},phaseSince{};JobStageSpan stageTrace{};
      bool transparent{},accepted_input_stale{},accepted_geom_stale{};
      UGpuMeshPipeline::GpuApplyTicket ticket{};
    };
    using Current=UChunkMeshCache::PendingGpuApply;
    struct OriginalDelivery {Original pending;GpuMeshProcessResult result;bool waiting{},applying{},cancelled{};};
    return {{"original_bytes",sizeof(Original)},{"current_bytes",sizeof(Current)},
      {"original_alignment",alignof(Original)},{"current_alignment",alignof(Current)},
      {"original_delivery_bytes",sizeof(OriginalDelivery)},{"current_delivery_bytes",sizeof(UChunkMeshCache::PackedGpuDelivery)},
      {"same_fixed_footprint",sizeof(Original)==sizeof(Current)&&alignof(Original)==alignof(Current)&&sizeof(OriginalDelivery)==sizeof(UChunkMeshCache::PackedGpuDelivery)},{"new_dynamic_owners",0}};
  }
  static Json StorageLayout()
  {
    // Frozen pre-repair ticket declaration,used only to compare compiled ABI.
    struct OriginalBakedMeshFollowUp
    {
      enum class Step { FaceDebt, Demand, Boundary, PackedSuccessor, LitPending };
      glm::ivec3 coord;uint64_t world_epoch,capture_generation,incarnation;
      uint32_t publish_count;uint8_t missing_faces;
      bool keep_packed,prefer_gpu,notify_lit;Step step{Step::FaceDebt};
    };
    using Current=UChunkMeshCache::BakedMeshFollowUp;
    return {{"original_ticket_bytes",sizeof(OriginalBakedMeshFollowUp)},{"current_ticket_bytes",sizeof(Current)},
      {"original_optional_bytes",sizeof(std::optional<OriginalBakedMeshFollowUp>)},{"current_optional_bytes",sizeof(std::optional<Current>)},
      {"original_ticket_alignment",alignof(OriginalBakedMeshFollowUp)},{"current_ticket_alignment",alignof(Current)},
      {"cache_bytes",sizeof(UChunkMeshCache)},{"new_dynamic_owners",0},
      {"same_fixed_footprint",sizeof(OriginalBakedMeshFollowUp)==sizeof(Current)&&alignof(OriginalBakedMeshFollowUp)==alignof(Current)&&sizeof(std::optional<OriginalBakedMeshFollowUp>)==sizeof(std::optional<Current>)}};
  }
  struct Regime
  {
    bool authority=ChunkDemandAuthorityEnabled(),cutover=ChunkDemandCutoverEnabled();
    explicit Regime(bool legacy){ChunkDemandCutoverEnabled()=false;ChunkDemandAuthorityEnabled()=!legacy;ChunkDemandCutoverEnabled()=!legacy;}
    ~Regime(){ChunkDemandCutoverEnabled()=false;ChunkDemandAuthorityEnabled()=authority;ChunkDemandCutoverEnabled()=cutover;}
  };
  struct Fixture
  {
    Native::Enclosure physical;
    int selected{};
    const glm::ivec3 other_y{0,-5,0};
    const ColumnRecord *accepted_record{};
    ColumnRecordBirthSource accepted_birth;
    uint64_t accepted_attempt{};
    double accepted_deadline{};
    bool held{},repeated{};
  };
  static bool Implemented(int n){return n==2||(n>=5&&n<=8);}
  static void Install(UWorld &world)
  {
    auto &stream=*world.Streaming;
    stream.EnsureStreamer(world.BlockWorld,*world.BlockRegistry,0,world.GetProceduralSettings());
    stream.InitStreamerCallbacks(world);
    auto &owner=stream.GetEmergeCoordinator();owner.SoftDeferPolicy.world=&world;
    owner.InstallSoftDeferCallbacks(*world.MeshService);
    owner.ResetFaceDebtEpoch(world);
    world.EnterLitGateActive=true;world.SyncEnterVisualGateQuiesceFlags();
    world.SetLightingRelightDeferred(false);
  }
  static void Configure(Fixture &f,int selected)
  {
    Native::Require(Implemented(selected),"original physical O03/O06-O09 membership");
    f.selected=selected;auto &p=f.physical;auto &w=p.world;
    if(selected==2)
    {
      Json setup;Native::ConfigureEnclosure(p,"focus",LightingMode::Full,setup);
      Native::EnclosureOperation(p);
      const auto *record=w.ColumnRecords.Find({0,0});
      Native::Require(record&&record->visual_obligation==VisualObligation::LightRepair&&record->visual_attempt_id&&record->visual_deadline_ms,
          "actual opened enclosure/admission creates existing LightRepair");
      f.accepted_record=record;f.accepted_attempt=record->visual_attempt_id;f.accepted_deadline=record->visual_deadline_ms;
      f.accepted_birth=w.ColumnRecords.ReadBirthSource();Install(w);
      Native::Require(w.ColumnRecords.Find({0,0})==record&&w.ColumnRecords.ReadBirthSource().Same(f.accepted_birth),"callback installation retains actual repair");
      return;
    }
    p.mode=(selected==6||selected==8)?LightingMode::Flat:LightingMode::Full;
    w.ProceduralTemplate.MinHeight=-80;w.ProceduralTemplate.MaxHeight=-17;w.ProceduralTemplate.SeaLevel=-40;
    w.BlockWorld.SetVerticalProfile({-80,-17,-40});w.SetSpawnPoint({8,-40,8});
    auto defs=std::make_shared<UBlockDefinitionStorage>();BlockDefinition stone;stone.Name="stone";stone.Physics=BlockPhysicsProfile::Solid();
    defs->ReplaceAll({{8,stone}},{{"stone",8}});w.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,defs);
    w.BlockWorld.SetFluidDefinitions(defs.get());w.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
    RenderSettings settings;settings.Lighting=p.mode;settings.LightingModeExplicit=true;settings.AsyncMeshing=false;settings.GpuPackedMeshing=false;settings.FrustumCulling=false;
    w.SetRenderSettings(settings);
    for(int x=0;x<16;++x)for(int z=0;z<16;++z)w.BlockWorld.SetBlock({x,-48,z},8);
    w.BlockWorld.SetBlock({8,-40,8},8);
    if(selected>=7)w.BlockWorld.SetBlock(f.other_y*16+glm::ivec3(1),8);
    Native::Settle(p);Install(w);auto &cache=w.GetMeshService().GetCache();
    if(p.mode==LightingMode::Full)
    {
      const auto light=w.BlockWorld.CaptureRenderLightSnapshot(p.coord);
      Native::Require(light&&p.bindings.BeginWorld(cache.GetCaptureStore().WorldEpoch(),light->GeometryInputs().world_geometry_identity,16,8u*SectionLightVolume::CellCount,8),"actual Full publication binding owner");
      cache.SetPrepareRenderLightFn([&p](uint64_t epoch,const SectionGeometryRenderInputs &geometry,const SectionRenderLightSnapshot &light){return p.bindings.Prepare(epoch,geometry,light);});
    }
    if(selected>=7)
    {
      cache.NoteFaceDebt(f.other_y);
      const auto *other=w.GetRenderDemandStore().Find(f.other_y);
      Native::Require(other&&other->face_debt_mask==63&&other->peer_face_debt_mask==63,"real separate Y debt before publisher");
    }
    f.accepted_record=w.ColumnRecords.Find({0,0});f.accepted_birth=w.ColumnRecords.ReadBirthSource();
    Native::Require(cache.GetPublishCount(p.coord)==0&&!w.GetMeshService().HasDrawableGreedyMesh(p.coord),"actual first publication,never erase a record to invent cold");
  }
  static void Operation(Fixture &f)
  {
    auto &w=f.physical.world;auto &cache=w.GetMeshService().GetCache();
    if(f.selected==2)
    {
      f.held=cache.HoldSoftDeferFirstMesh(f.physical.coord);
      f.repeated=cache.HoldSoftDeferFirstMesh(f.physical.coord);
    }
    else w.GetMeshService().RebuildChunkImmediate(w.BlockWorld,*w.BlockRegistry,f.physical.coord);
  }
  static Json Inspect(Fixture &f)
  {
    auto &p=f.physical;auto &w=p.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
    const auto *record=w.ColumnRecords.Find({0,0});const auto *demand=w.GetRenderDemandStore().Find(p.coord);
    const auto *other=w.GetRenderDemandStore().Find(f.other_y);
    const bool data=w.BlockWorld.GetBlock({8,-40,8})==8&&w.BlockWorld.GetBlock({8,f.selected==2?-56:-48,8})==8;
    const bool same_record=!f.accepted_record||record==f.accepted_record;
    const bool other_kept=f.selected<7||(other&&other->face_debt_mask==63&&other->peer_face_debt_mask==63&&w.BlockWorld.GetBlock(f.other_y*16+glm::ivec3(1))==8);
    const bool repair=record&&record==f.accepted_record&&record->visual_obligation==VisualObligation::LightRepair&&record->visual_attempt_id==f.accepted_attempt&&record->visual_deadline_ms==f.accepted_deadline&&w.ColumnRecords.ReadBirthSource().Same(f.accepted_birth);
    const bool predecessor=f.selected!=2||(cache.GetPublishCount(p.coord)==p.publication&&Native::EnclosureMeshDigest(p)==p.predecessor_digest&&mesh.HasDrawableGreedyMesh(p.coord));
    const bool published=cache.GetPublishCount(p.coord)>0&&mesh.HasDrawableGreedyMesh(p.coord)&&cache.ChunkHasLitDrawableFace(p.coord)&&w.HasCurrentChunkSlicePublication(p.coord)&&cache.IsPublishedMeshCurrentForInputs(p.coord,w.BlockWorld);
    const bool lit=record&&record->visual_obligation==VisualObligation::LitDrawable&&record->visual_attempt_id==0&&record->visual_deadline_ms==0;
    const bool complete=data&&same_record&&other_kept&&predecessor&&(f.selected==2?(f.held&&f.repeated&&repair&&cache.IsSoftDeferHeld(p.coord)):(published&&lit));
    return {{"complete",complete},{"data_preserved",data},{"accepted_record_preserved",same_record},{"other_y_debt_preserved",other_kept},{"predecessor_preserved",predecessor},
      {"light_repair_preserved",repair},{"actual_lit_commit",lit},{"current_physical_publication",published},{"publication",cache.GetPublishCount(p.coord)},
      {"held",cache.IsSoftDeferHeld(p.coord)},{"visual_obligation",record?int(record->visual_obligation):-1},{"record_face_debt",record?int(record->face_debt_mask):0},
      {"other_y_face_debt",other?int(other->face_debt_mask):0},{"published_coverage",demand?demand->published_coverage_gen:0},
      {"readiness",{
        {"world_current",w.HasCurrentChunkSlicePublication(p.coord)},
        {"cache_inputs_current",cache.IsPublishedMeshCurrentForInputs(p.coord,w.BlockWorld)},
        {"has_mesh_satisfying_column_ready",mesh.HasMeshSatisfyingColumnReady(p.coord)},
        {"drawable",mesh.HasDrawableGreedyMesh(p.coord)},{"lit_face",cache.ChunkHasLitDrawableFace(p.coord)},
        {"dirty",mesh.IsChunkMeshDirty(p.coord)},{"provisional",cache.HasProvisionalLightPreview(p.coord)},
        {"remesh_after_apply",mesh.IsRemeshAfterApplyPending(p.coord)},
        {"inflight",mesh.HasInflightMeshBuild(p.coord)},{"pending_gpu_apply",mesh.IsPendingGpuApply(p.coord)},
        {"gpu_extract",mesh.IsGpuExtractInFlight(p.coord)},{"pending_capture",cache.HasPendingCaptureWork(p.coord)},
        {"current_settlement",w.HasCurrentChunkSliceLightSettlement(p.coord)},
        {"complete_sampling_calculation",w.BlockWorld.HasCompleteLightSamplingCalculation(p.coord,w.BlockRegistry->GetDefinitionsCatalogSnapshot())},
        {"current_geom",mesh.GetChunkMeshRevision(p.coord)},
        {"published_geom",cache.GetMeshPublishRevs(p.coord).geom_rev},
        {"published_light",cache.GetMeshPublishRevs(p.coord).light_rev},
        {"meshed_light",cache.GetMeshedLightRevision(p.coord)},
        {"current_light",w.BlockWorld.GetChunkManager().GetChunk(p.coord)->GetLightFieldRevision()},
        {"demand_present",demand!=nullptr},{"desired_geom",demand?demand->desired_geom_rev:0},
        {"demand_published_geom",demand?demand->published_geom_rev:0},
        {"desired_light",demand?demand->desired_light_rev:0},
        {"demand_published_light",demand?demand->published_light_rev:0},
        {"desired_coverage",demand?demand->desired_coverage_gen:0},
        {"demand_settled_light",demand?demand->settled_light_rev:0},
        {"demand_settled_block_id",demand?demand->settled_block_id_rev:0},
        {"current_block_id",w.BlockWorld.GetChunkManager().GetChunk(p.coord)->GetBlockIdRevision()},
        {"demand_has_settled_light",demand&&demand->has_settled_light},
        {"demand_world_epoch",demand?demand->world_epoch:0},
        {"current_world_epoch",cache.GetCaptureStore().WorldEpoch()},
        {"demand_incarnation",demand?demand->incarnation:0},
        {"current_incarnation",w.BlockWorld.GetChunkManager().GetChunk(p.coord)->GetIncarnation()},
        {"authority",ChunkDemandAuthorityEnabled()},{"cutover",ChunkDemandCutoverEnabled()}}},
      {"birth_unchanged",w.ColumnRecords.ReadBirthSource().Same(f.accepted_birth)},{"profile",p.mode==LightingMode::Full?"full":"flat"}};
  }
  static Json Finish(Fixture &f)
  {
    if(f.selected!=2)return Inspect(f);
    auto result=Native::FinishEnclosure(f.physical);
    const auto *record=f.physical.world.GetColumnRecords().Find({0,0});
    result["actual_lit_commit"]=record&&record->visual_obligation==VisualObligation::LitDrawable;
    result["complete"]=bool(result["complete"])&&bool(result["actual_lit_commit"]);return result;
  }
  struct PipelinePoint
  {
    size_t pending{},queued{},kicked{},dispatched{},index_entries{},free_slots{};
    uint64_t mutation_epoch{},index_epoch{},active_revision{};
    bool index_target{},extract_target{};
  };
  static PipelinePoint PipelineAllocationPoint(UWorld &w,glm::ivec3 coord) noexcept
  {
    auto &cache=w.GetMeshService().GetCache();PipelinePoint p;
    p.pending=cache.PendingGpuApplies.size();p.index_entries=cache.PendingGpuIndex.size();
    p.mutation_epoch=cache.PendingGpuMutationEpoch;p.index_epoch=cache.PendingGpuIndexEpoch;
    p.index_target=cache.PendingGpuIndex.find(coord)!=cache.PendingGpuIndex.end();p.extract_target=cache.GpuExtractInFlight.count(coord)!=0;
    const auto active=cache.ActiveMeshSourceRevision.find(coord);if(active!=cache.ActiveMeshSourceRevision.end())p.active_revision=active->second;
    for(const auto &packet:cache.PendingGpuApplies)
    {p.queued+=packet.phase==UChunkMeshCache::PendingGpuApply::Phase::Queued;p.kicked+=packet.phase==UChunkMeshCache::PendingGpuApply::Phase::Kicked;p.dispatched+=packet.phase==UChunkMeshCache::PendingGpuApply::Phase::Dispatched;}
    if(const auto *pipeline=cache.GetGpuMeshPipeline())p.free_slots=pipeline->GetAllocator().GetFreeSlotCount();
    return p;
  }
  static Json ReportPipelinePoint(const PipelinePoint &p)
  {return {{"pending",p.pending},{"queued",p.queued},{"kicked",p.kicked},{"dispatched",p.dispatched},{"index_entries",p.index_entries},
    {"free_slots",p.free_slots},{"mutation_epoch",p.mutation_epoch},{"index_epoch",p.index_epoch},{"active_revision",p.active_revision},
    {"index_target",p.index_target},{"extract_target",p.extract_target}};}
  static Json DeliveryOwners(UWorld &w,glm::ivec3 coord)
  {
    auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
    const auto *chunk=w.GetBlockWorld().GetChunkManager().GetChunk(coord);
    bool deferred=false;
    for(auto *link=cache.DeferredSynchronousMeshes.next;link!=&cache.DeferredSynchronousMeshes;link=link->next)
      deferred|=chunk&&link->chunk==chunk;
    const bool followup=cache.BakedMeshFollowUp_&&cache.BakedMeshFollowUp_->coord==coord;
    const bool delivery=cache.SynchronousMeshDelivery_&&cache.SynchronousMeshDelivery_->coord==coord;
    const bool retry=w.SettledDrawGateMeshRepairRetries.find(coord)!=w.SettledDrawGateMeshRepairRetries.end();
    const bool dirty=mesh.IsChunkMeshDirty(coord),held=cache.IsSoftDeferHeld(coord),current=w.HasCurrentChunkSlicePublication(coord);
    const auto active=cache.ActiveMeshSourceRevision.find(coord);
    const auto vertices=cache.GreedyVertexCountByChunk.find(coord);
    const auto resident=cache.GreedyCache.find(coord);
    bool returned=false;for(const auto &result:cache.ReturnedMeshResults_)returned|=result.coord==coord;
    unsigned kick_notice=0;bool live_ticket=false;
    for(const auto &packet:cache.PendingGpuApplies)if(packet.coord==coord)
    {kick_notice=static_cast<unsigned>(packet.kick_notice_step);live_ticket|=packet.ticket.valid||packet.ticket.awaitingCounters;}
    const bool awaiting=cache.GeometryAwaitingLight_.find(coord)!=cache.GeometryAwaitingLight_.end();
    const bool cpu=cache.HasCpuMeshBuildInFlight(coord),gpu=mesh.IsPendingGpuApply(coord);
    const bool packed=cache.HasGpuDeliveryOwner()&&cache.GpuDelivery_->pending.coord==coord;
    const bool handoff=packed&&cache.GpuDelivery_->kick_handoff;
    if(handoff){const auto &packet=cache.GpuDelivery_->pending;kick_notice=static_cast<unsigned>(packet.kick_notice_step);live_ticket=packet.ticket.valid||packet.ticket.awaitingCounters;}
    const auto notices=resident==cache.GreedyCache.end()?0:resident->second.PendingNotice.stages;
    int32_t dirty_index=-1,dirty_size=0;
    const int dirty_lane=cache.GetDirtyQueueTrace(coord,dirty_index,dirty_size);
    return {{"dirty",dirty},{"resident_deferred",deferred},{"baked_followup",followup},{"synchronous_delivery",delivery},
      {"dirty_lane",dirty_lane},{"dirty_index",dirty_index},{"dirty_lane_size",dirty_size},
      {"first_mesh_count",cache.Dirty.GetFirstMeshCount()},{"remesh_count",cache.Dirty.GetRemeshCount()},
      {"sync_cursors",cache.SynchronousDirtyCursor_},{"sync_remesh_next",cache.SynchronousDirtyRemeshNext_},
      {"returned_result",returned},{"awaiting_light",awaiting},{"cpu_result",cpu},{"pending_gpu",gpu},
      {"packed_delivery",packed},{"publication_notice_stages",notices},
      {"cpu_fallback_latched",cache.CpuMeshRecovery.count(coord)!=0},
      {"kick_notice_step",kick_notice},{"gpu_ticket_retained",live_ticket},
      {"kick_handoff",handoff},
      {"active_identity",active!=cache.ActiveMeshSourceRevision.end()},
      {"active_revision",active==cache.ActiveMeshSourceRevision.end()?0:active->second},
      {"delivery_batches",delivery?cache.SynchronousMeshDelivery_->batches.size():0},
      {"resident_batches",resident==cache.GreedyCache.end()?0:resident->second.batches.size()},
      {"vertex_count",vertices==cache.GreedyVertexCountByChunk.end()?0:vertices->second},{"vertex_total",cache.GreedyVertexCountTotal},
      {"settled_repair_retry",retry},{"held",held},{"current",current},
      {"accepted_work_owned",current||dirty||deferred||followup||delivery||retry||held||returned||awaiting||cpu||gpu||packed||notices!=0},
      {"publication",cache.GetPublishCount(coord)},{"incarnation",chunk?chunk->GetIncarnation():0},
      {"world_epoch",cache.GetCaptureStore().WorldEpoch()}};
  }
  static Json RefusalOwners(Fixture &f){return DeliveryOwners(f.physical.world,f.physical.coord);}
  static Json MeshConsumerPolicy(UWorld &world)
  {
    auto &mesh=world.GetMeshService();auto &cache=mesh.GetCache();
    const auto &tick=mesh.GetLastRebuildTickStats();const auto &defer=cache.GetLastMeshSnapshotDeferStats();
    return {{"focus_valid",cache.MeshFocusValid},{"focus",{cache.MeshFocusGroundChunk.x,cache.MeshFocusGroundChunk.y,cache.MeshFocusGroundChunk.z}},
      {"focus_radius",cache.MeshFocusRadiusChunks},{"frame_epoch",cache.MeshFocusFrameEpoch},
      {"completed",tick.Completed},{"scheduled",tick.Scheduled},{"sync_rebuilt",tick.SyncRebuilt},
      {"defer_missing_band",defer.MissingCaptureBand},{"defer_dependency_changed",defer.DependencyChanged},
      {"defer_publication",defer.PublicationRejected},{"defer_missing_faces",defer.MissingNeighborFaces},
      {"defer_allocation",defer.AllocationRefused}};
  }
  static unsigned RecoverRefusal(Fixture &f)
  {
    if(f.selected==2){Operation(f);return 1;}
    auto &w=f.physical.world;unsigned rounds=0;
    for(;rounds<8;++rounds)
    {
      UFrameDeadline::Get().BeginFrame(50);
      w.GetMeshService().RebuildDirtyChunksWithStats(w.GetBlockWorld(),w.GetBlockRegistry(),8,8,true,8,50.0,true);
      if(Inspect(f)["complete"])return rounds+1;
    }
    return rounds;
  }
  static Json RunNative(int selected)
  {
    Json out={{"schema","b05-original-physical-operation.v1"},{"status","FAIL"},{"selected_case",selected},{"B05_complete",false}};
    try
    {
      Native::Require(Implemented(selected),"original physical case implemented");out["storage_layout"]=StorageLayout();Regime regime(selected==5||selected==6);Native::Deadline deadline;Fixture f;Configure(f,selected);
      const auto started=std::chrono::steady_clock::now();
      Operation(f);out["operation"]=Inspect(f);Native::Require(out["operation"]["complete"],"actual original physical operation");
      out["consumer"]=Finish(f);Native::Require(out["consumer"]["complete"],"actual current physical successor");
      out["physical_seconds"]=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
      Native::Require(out["physical_seconds"].get<double>()<=10.0,"original ten-second physical completion bound");
      const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
      Native::Require(caps.ProbeCompleted&&!caps.GlVersion.empty(),"actual queried GL driver");
      out["status"]="PASS_SCOPED_ORIGINAL_PHYSICAL_CASE_FULL51_AND_B05_OPEN";
    }
    catch(const std::exception &error){out["exception"]=error.what();}
    return out;
  }
};
}
