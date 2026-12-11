#pragma once
#include "Test/Native/CoordinatorPhysicalWriterCases.h"
#include "World/Streaming/SeaSeamRemeshPolicy.h"
#include "World/Mesh/Contracts/MeshNeighborPolicy.h"
#include <algorithm>
#include "Render/GlIncludes.h"

namespace cutum
{
struct CoordinatorCoverageWriterProbe
{
  using Native=ColumnRecordNativeWriterProbe;
  using Json=Native::Json;
  using Clock=std::chrono::steady_clock;
  struct Regime
  {
    bool authority=ChunkDemandAuthorityEnabled(),cutover=ChunkDemandCutoverEnabled();
    explicit Regime(int n){ChunkDemandCutoverEnabled()=false;ChunkDemandAuthorityEnabled()=n!=0;ChunkDemandCutoverEnabled()=n==2;}
    ~Regime(){ChunkDemandCutoverEnabled()=false;ChunkDemandAuthorityEnabled()=authority;ChunkDemandCutoverEnabled()=cutover;}
  };
  struct State
  {
    uint64_t publisher_coverage{},publisher_desired{},publisher_incarnation{},target_wait{};
    uint64_t target_geometry{},target_published_geometry{};
    uint32_t publisher_publication{},target_publication{};
    unsigned target_frames{},target_column_mask{},target_peer_mask{},target_overlay_mask{},other_y_mask{};
    size_t coalesced{},dependencies{};
    bool publisher_drawable{},publisher_current{},target_current{},target_dirty{},target_coalesced{},data{},accepted_record{};
  };
  struct Fixture
  {
    UWorld world{nullptr,nullptr};
    int selected{},regime{},face{};
    const glm::ivec3 target{0},retained{2,2,2};
    glm::ivec3 delta{1,0,0},publisher{-1,0,0},second{1,0,0},other_y{};
    const ColumnRecord *target_record{},*retained_record{};
    uint32_t retained_publication{};
    uint64_t prior_publisher_incarnation{};
    Clock::time_point started=Clock::now();
    ColumnRecordBirthSource before_birth;
    State before,first,after;
    unsigned bootstrap_rounds{};
    bool frame_between{};
    unsigned operation_steps{};
    Json bootstrap_operands=Json::array();
  };
  static bool Implemented(int n){return n>=38&&n<=50;}
  static int RegimeFor(int n){return n==38?0:(n==39?1:2);}
  static bool Pair(const Fixture &f){return f.selected==47||f.selected==48;}
  static bool Vertical(const Fixture &f){return f.selected==49||f.selected==50;}
  static bool Rejected(const Fixture &f){return f.selected==45||f.selected==46;}
  static double Seconds(const Fixture &f){return std::chrono::duration<double>(Clock::now()-f.started).count();}
  static void InTime(const Fixture &f){Native::Require(Seconds(f)<=10.0,"original ten-second coverage completion bound");}
  static void Plane(UWorld &w,glm::ivec3 coord)
  {
    for(int z=0;z<16;++z)for(int x=0;x<16;++x)w.GetBlockWorld().SetBlock(coord*16+glm::ivec3(x,8,z),8);
  }
  static UChunkEmergeCoordinator &Owner(UWorld &w)
  {return const_cast<UWorldStreaming *>(w.GetStreamingService())->GetEmergeCoordinator();}
  static void ConsumeDebtRepairs(Fixture &f,int budget){Owner(f.world).DrainFaceDebtRepairs(f.world,budget);}
  static Json DataOperands(Fixture &f)
  {
    auto &w=f.world;const auto *record=w.GetColumnRecords().Find({f.retained.x,f.retained.z});
    return {{"target_voxel",w.GetBlockWorld().GetBlock(f.target*16+glm::ivec3(8,8,8))},
      {"corner_voxel",w.GetBlockWorld().GetBlock(f.retained*16+glm::ivec3(8))},
      {"corner_record_same",record==f.retained_record},{"corner_voxels_ready",record&&record->emerge==ColumnEmergeState::VoxelsReady},
      {"corner_current",w.HasCurrentChunkSlicePublication(f.retained)},{"corner_inputs_current",w.GetMeshService().GetCache().IsPublishedMeshCurrentForInputs(f.retained,w.GetBlockWorld())},{"corner_publication",w.GetMeshService().GetCache().GetPublishCount(f.retained)},{"corner_expected_publication",f.retained_publication}};
  }
  static Json DebtRepairState(Fixture &f)
  {
    const auto &owner=Owner(f.world);const auto *publisher=f.world.GetRenderDemandStore().Find(f.publisher);
    const auto *target=f.world.GetRenderDemandStore().Find(f.target);
    bool integrity=owner.PendingFaceDebtRepairs_.size()==owner.PendingFaceDebtRepairSet_.size();
    for(const auto &coord:owner.PendingFaceDebtRepairSet_)
      integrity=integrity&&std::count(owner.PendingFaceDebtRepairs_.begin(),owner.PendingFaceDebtRepairs_.end(),coord)==1;
    return {{"queue_integrity",integrity},{"queue_count",owner.PendingFaceDebtRepairs_.size()},{"membership_count",owner.PendingFaceDebtRepairSet_.size()},
      {"publisher_queued",owner.PendingFaceDebtRepairSet_.count(f.publisher)!=0},{"target_queued",owner.PendingFaceDebtRepairSet_.count(f.target)!=0},
      {"publisher_faces",publisher?int(publisher->face_debt_mask):0},{"publisher_peer_faces",publisher?int(publisher->peer_face_debt_mask):0},
      {"publisher_overlay_faces",publisher?int(publisher->overlay_face_debt_mask):0},
      {"target_coverage",target?target->published_coverage_gen:0},{"target_desired",target?target->desired_coverage_gen:0}};
  }
  static uint64_t Coverage(const UWorld &w,glm::ivec3 coord)
  {const auto *r=w.GetRenderDemandStore().Find(coord);return r?r->published_coverage_gen:0;}
  static void Publish(Fixture &f,glm::ivec3 coord)
  {InTime(f);auto &w=f.world;w.GetMeshService().RebuildChunkImmediate(w.GetBlockWorld(),w.GetBlockRegistry(),coord);}
  static void Maintain(Fixture &f)
  {
    auto &w=f.world;for(int n=0;n<8&&w.GetMeshService().GetMeshDependencyInvalidationBacklogN();++n)
    {InTime(f);UFrameDeadline::Get().BeginFrame(50);w.GetMeshService().RebuildDirtyChunksWithStats(w.GetBlockWorld(),w.GetBlockRegistry(),0,0,false,0,0.0,true);}
  }
  static State Capture(Fixture &f)
  {
    auto &w=f.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();State s;
    const auto *pub=w.GetRenderDemandStore().Find(f.publisher);const auto *target=w.GetRenderDemandStore().Find(f.target);
    const auto *record=w.GetColumnRecords().Find({0,0});const auto *other=w.GetRenderDemandStore().Find(f.other_y);
    const auto *chunk=w.GetBlockWorld().GetChunkManager().GetChunk(f.publisher);
    s.publisher_coverage=pub?pub->published_coverage_gen:0;s.publisher_desired=pub?pub->desired_coverage_gen:0;
    s.publisher_incarnation=chunk?chunk->GetIncarnation():0;s.target_wait=target?target->waiting_peer_gen[f.face]:0;
    s.target_geometry=mesh.GetChunkMeshRevision(f.target);s.target_published_geometry=cache.GetMeshPublishRevs(f.target).geom_rev;
    s.publisher_publication=cache.GetPublishCount(f.publisher);s.target_publication=cache.GetPublishCount(f.target);
    s.target_frames=record?record->face_debt_frames:0;s.target_column_mask=record?record->face_debt_mask:0;
    s.target_peer_mask=target?target->peer_face_debt_mask:0;s.target_overlay_mask=target?target->overlay_face_debt_mask:0;
    s.other_y_mask=other?other->face_debt_mask:0;s.coalesced=Owner(w).SeaSeamRemeshCoalesceCols.size();
    // The target is exactly(0,0,0);its production packed coalescing key is512.
    s.target_coalesced=Owner(w).SeaSeamRemeshCoalesceCols.count(uint64_t{512})!=0;
    s.dependencies=mesh.GetMeshDependencyInvalidationBacklogN();s.publisher_drawable=mesh.HasDrawableGreedyMesh(f.publisher);
    s.publisher_current=w.HasCurrentChunkSlicePublication(f.publisher);s.target_current=w.HasCurrentChunkSlicePublication(f.target);
    s.target_dirty=mesh.IsChunkMeshDirty(f.target);
    s.data=w.GetBlockWorld().GetBlock(f.target*16+glm::ivec3(8,8,8))==8&&w.GetBlockWorld().GetBlock(f.retained*16+glm::ivec3(8))==8&&
      w.GetColumnRecords().Find({f.retained.x,f.retained.z})==f.retained_record&&f.retained_record&&f.retained_record->emerge==ColumnEmergeState::VoxelsReady&&
      cache.GetPublishCount(f.retained)==f.retained_publication;
    s.accepted_record=!f.target_record||record==f.target_record;return s;
  }
  static Json Report(const State &s)
  {
    return {{"publisher_coverage",s.publisher_coverage},{"publisher_desired",s.publisher_desired},{"publisher_incarnation",s.publisher_incarnation},
      {"target_wait",s.target_wait},{"target_geometry",s.target_geometry},{"target_published_geometry",s.target_published_geometry},
      {"publisher_publication",s.publisher_publication},{"target_publication",s.target_publication},{"target_frames",s.target_frames},
      {"target_column_mask",s.target_column_mask},{"target_peer_mask",s.target_peer_mask},{"target_overlay_mask",s.target_overlay_mask},
      {"other_y_mask",s.other_y_mask},{"coalesced",s.coalesced},{"target_coalesced",s.target_coalesced},{"dependencies",s.dependencies},
      {"publisher_drawable",s.publisher_drawable},{"publisher_current",s.publisher_current},{"target_current",s.target_current},{"target_dirty",s.target_dirty},
      {"data_preserved",s.data},{"accepted_record_preserved",s.accepted_record}};
  }
  static Json BootstrapOperands(Fixture &f,glm::ivec3 coord)
  {
    auto &w=f.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
    const auto *r=w.GetRenderDemandStore().Find(coord);const auto *c=w.GetBlockWorld().GetChunkManager().GetChunk(coord);
    const auto p=cache.GetMeshPublishRevs(coord);
    int32_t queue_index=-1,queue_size=0;const auto queue_kind=cache.GetDirtyQueueTrace(coord,queue_index,queue_size);
    return {{"queue_kind",queue_kind},{"queue_index",queue_index},{"queue_size",queue_size},{"queue_age",cache.GetDirtyQueueAgeFrames(coord)},{"coord",{coord.x,coord.y,coord.z}},{"demand_present",r!=nullptr},{"chunk_present",c!=nullptr},{"active_attempt",r&&r->has_active_attempt},
      {"greedy",mesh.HasGreedyMesh(coord)},{"drawable",mesh.HasDrawableGreedyMesh(coord)},
      {"mesh_satisfying_ready",mesh.HasMeshSatisfyingColumnReady(coord)},{"stable_face_debt",w.HasStablePublishedFaceDebt(coord)},
      {"inputs_current",cache.IsPublishedMeshCurrentForInputs(coord,w.GetBlockWorld())},
      {"dirty",mesh.IsChunkMeshDirty(coord)},{"raa",mesh.IsRemeshAfterApplyPending(coord)},
      {"inflight",mesh.HasInflightMeshBuild(coord)},{"capture",cache.HasPendingCaptureWork(coord)},
      {"soft_held",mesh.IsSoftDeferHeld(coord)},{"gpu_apply",mesh.IsPendingGpuApply(coord)},
      {"gpu_extract",mesh.IsGpuExtractInFlight(coord)},{"geometry",mesh.GetChunkMeshRevision(coord)},
      {"published_geometry",p.geom_rev},{"published_light",p.light_rev},{"current_light",c?c->GetLightFieldRevision():0},
      {"epoch",cache.GetCaptureStore().WorldEpoch()},{"incarnation",c?c->GetIncarnation():0},
      {"demand_epoch",r?r->world_epoch:0},{"demand_incarnation",r?r->incarnation:0},
      {"desired_geometry",r?r->desired_geom_rev:0},{"demand_published_geometry",r?r->published_geom_rev:0},
      {"desired_light",r?r->desired_light_rev:0},{"demand_published_light",r?r->published_light_rev:0},
      {"desired_coverage",r?r->desired_coverage_gen:0},{"published_coverage",r?r->published_coverage_gen:0},
      {"face_mask",r?int(r->face_debt_mask):0},{"peer_mask",r?int(r->peer_face_debt_mask):0},{"overlay_mask",r?int(r->overlay_face_debt_mask):0},
      {"waiting",r?Json(r->waiting_peer_gen):Json::array()},{"retained_successor",r&&r->retained_awaiting_successor}};
  }
  static Json PublisherPeerOperands(Fixture &f)
  {
    Json out=Json::array();
    for(int face=0;face<6;++face)out.push_back(BootstrapOperands(f,f.publisher+ChunkMeshFaceNeighborDelta(face)));
    return out;
  }
  static void Configure(Fixture &f,int selected)
  {
    Native::Require(Implemented(selected),"original O39-O51 coverage membership");f.selected=selected;f.regime=RegimeFor(selected);
    if(selected>=41&&selected<=44)
    {static constexpr glm::ivec3 directions[]={{1,0,0},{-1,0,0},{0,0,1},{0,0,-1}};f.delta=directions[selected-41];}
    if(selected==49)f.delta={0,1,0};if(selected==50)f.delta={0,-1,0};
    f.publisher=f.target-f.delta;f.second=f.target+f.delta;f.other_y=f.publisher+glm::ivec3(0,2,0);
    f.face=ChunkMeshFaceIndexForDelta(-f.delta);Native::Require(f.face>=0&&f.face<6,"actual target face toward publisher");
    auto &w=f.world;w.ProceduralTemplate.MinHeight=-128;w.ProceduralTemplate.MaxHeight=47;w.ProceduralTemplate.SeaLevel=-100;
    w.BlockWorld.SetVerticalProfile({-128,47,-100});w.SetSpawnPoint({8,8,8});
    auto defs=std::make_shared<UBlockDefinitionStorage>();BlockDefinition stone;stone.Name="stone";stone.Physics=BlockPhysicsProfile::Solid();
    defs->ReplaceAll({{8,stone}},{{"stone",8}});w.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,defs);
    w.BlockWorld.SetFluidDefinitions(defs.get());w.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
    RenderSettings settings;settings.Lighting=LightingMode::Flat;settings.LightingModeExplicit=true;settings.AsyncMeshing=false;settings.GpuPackedMeshing=false;settings.FrustumCulling=false;w.SetRenderSettings(settings);
    for(int y=-2;y<=2;++y)for(int z=-2;z<=2;++z)for(int x=-2;x<=2;++x)
    {const auto block=glm::ivec3(x,y,z)*16+glm::ivec3(8);w.BlockWorld.SetBlock(block,8);w.BlockWorld.SetBlock(block,0);}
    Plane(w,f.target);w.BlockWorld.SetBlock(f.retained*16+glm::ivec3(8),8);
    if(selected==40)w.BlockWorld.SetBlock(f.other_y*16+glm::ivec3(8),8);
    w.GetLightingPipeline().FillAllLoadedChunks(w.BlockWorld);
    auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
    for(int y=-2;y<=2;++y)for(int z=-2;z<=2;++z)for(int x=-2;x<=2;++x)Publish(f,{x,y,z});
    Native::Require(w.GetColumnRecords().Size()==0&&!mesh.HasDrawableGreedyMesh(f.publisher)&&cache.GetPublishCount(f.publisher)>0&&mesh.HasDrawableGreedyMesh(f.target),"actual published empty publisher/solid target without erased records");
    CoordinatorPhysicalWriterProbe::Install(w);
    if(f.regime)
    {
      for(int y=-2;y<=2;++y)for(int z=-2;z<=2;++z)for(int x=-2;x<=2;++x)
      {const glm::ivec3 coord(x,y,z);if(selected!=45||coord!=f.publisher)cache.NoteFaceDebt(coord);}
      for(unsigned n=0;n<4;++n)
      {
        InTime(f);Owner(w).DrainFaceDebtRepairs(w,125);++f.bootstrap_rounds;
        Json operands={{"publisher",BootstrapOperands(f,f.publisher)},{"peers",Json::array()}};
        for(int face=0;face<6;++face)operands["peers"].push_back(BootstrapOperands(f,f.publisher+ChunkMeshFaceNeighborDelta(face)));
        f.bootstrap_operands.push_back(std::move(operands));
        if(selected==45||Coverage(w,f.publisher)>0)break;
      }
      if(selected!=45)Native::Require(Coverage(w,f.publisher)>0,"actual normal debt consumer produces qualified publisher coverage");
      Maintain(f);
    }
    else cache.NoteFaceDebt(f.publisher);
    if(selected==46)
    {
      cache.NoteFaceDebt(f.target);f.prior_publisher_incarnation=w.BlockWorld.GetChunkManager().GetChunk(f.publisher)->GetIncarnation();
      mesh.RemoveChunk(f.publisher);w.BlockWorld.GetChunkManager().RemoveChunk(f.publisher);
      const auto block=f.publisher*16+glm::ivec3(8);w.BlockWorld.SetBlock(block,8);w.BlockWorld.SetBlock(block,0);
      w.GetLightingPipeline().FillAllLoadedChunks(w.BlockWorld);cache.NoteFaceDebt(f.publisher);
    }
    Plane(w,f.publisher);if(Pair(f))Plane(w,f.second);
    if(selected==40)cache.NoteFaceDebt(f.other_y);
    if(Vertical(f))cache.NoteFaceDebt(f.target);
    mesh.MarkTerrainChunkMeshDirtySeamed({f.publisher.x,0,f.publisher.z},f.publisher.y*16,f.publisher.y*16+15,false,MeshRevisionBumpReason::PersistenceTerrainLoad);
    if(Pair(f))mesh.MarkTerrainChunkMeshDirtySeamed({f.second.x,0,f.second.z},f.second.y*16,f.second.y*16+15,false,MeshRevisionBumpReason::PersistenceTerrainLoad);
    w.SetColumnEmergeState({f.retained.x,0,f.retained.z},ColumnEmergeState::VoxelsReady);
    f.retained_record=w.GetColumnRecords().Find({f.retained.x,f.retained.z});f.retained_publication=cache.GetPublishCount(f.retained);
    f.target_record=w.GetColumnRecords().Find({0,0});f.before_birth=w.GetColumnRecords().ReadBirthSource();
    Owner(w).BeginFrame(w.GetProceduralSettings(),0.0f,1,16.0);f.before=Capture(f);
    Native::Require(f.before.data&&!f.before.publisher_drawable&&f.before.target_publication>0,"actual retained prepared data/target and empty publisher");
    if(f.regime&&!Rejected(f))Native::Require(f.before.publisher_coverage>0,"real nonzero publisher coverage before actual first drawable");
    if(selected==45)Native::Require(f.before.publisher_coverage==0,"actual unknown publisher remains unknown");
    if(selected==46)Native::Require(f.before.publisher_incarnation!=f.prior_publisher_incarnation&&f.before.publisher_coverage==0&&f.before.target_wait>0,"actual recreated publisher is below retained required generation");
    if(selected==40)Native::Require(f.before.other_y_mask==63,"actual independent nonadjacent Y debt before publisher");
    InTime(f);
  }
  static void Operation(Fixture &f)
  {
    f.operation_steps|=1;Publish(f,f.publisher);f.operation_steps|=2;f.first=Capture(f);
    if(Pair(f))
    {
      if(f.selected==48){Owner(f.world).BeginFrame(f.world.GetProceduralSettings(),0.0f,1,16.0);f.frame_between=true;f.operation_steps|=4;}
      f.operation_steps|=8;Publish(f,f.second);f.operation_steps|=16;
    }
    f.after=Capture(f);f.operation_steps|=32;
  }
  static bool OperationComplete(const Fixture &f)
  {
    const auto &s=f.after;if(!s.data||!s.accepted_record||!s.publisher_drawable||!s.publisher_current||s.target_publication!=f.before.target_publication)return false;
    if(f.selected==38||f.selected==39)
    {const auto *r=f.world.GetColumnRecords().Find({f.publisher.x,f.publisher.z});return r&&r->face_debt_mask==0&&(f.selected==38||s.publisher_coverage>0);}
    if(f.selected==40)
    {const auto *r=f.world.GetColumnRecords().Find({f.publisher.x,f.publisher.z});return r&&r->face_debt_mask!=0&&s.other_y_mask==63&&s.publisher_coverage>0;}
    if(Rejected(f))return s.publisher_coverage==0&&s.target_frames==f.before.target_frames&&!s.target_coalesced&&
      s.target_dirty==f.before.target_dirty&&s.target_peer_mask==f.before.target_peer_mask&&s.target_wait==f.before.target_wait&&
      (f.selected==45||s.publisher_coverage<s.target_wait);
    if(Vertical(f))return s.publisher_coverage>0&&s.target_frames==f.before.target_frames&&s.dependencies>0&&
      (s.target_peer_mask&(1u<<f.face))==0&&(f.before.target_peer_mask&(1u<<f.face))!=0;
    if(Pair(f))return f.first.target_frames>f.before.target_frames&&f.first.target_coalesced&&s.target_dirty&&
      (f.selected==47?s.target_frames==f.first.target_frames:(f.frame_between&&s.target_frames>f.first.target_frames));
    return s.publisher_coverage>0&&s.target_frames>f.before.target_frames&&s.target_coalesced&&s.target_dirty;
  }
  static Json Finish(Fixture &f)
  {
    if(Rejected(f))return {{"complete",OperationComplete(f)},{"expected_unresolved_gate",true},{"actual_recovery_complete",false}};
    if(f.selected==38)return {{"complete",OperationComplete(f)},{"publisher_current",f.world.HasCurrentChunkSlicePublication(f.publisher)}};
    Maintain(f);Publish(f,f.target);Maintain(f);
    auto state=Capture(f);Json out=Report(state);out["complete"]=state.data&&state.accepted_record&&state.target_current&&state.target_publication>f.before.target_publication;
    out["actual_current_successor"]=state.target_current;
    out["independent_other_y_preserved"]=f.selected!=40||state.other_y_mask==63;
    if(f.selected==40)out["complete"]=bool(out["complete"])&&state.other_y_mask==63;
    return out;
  }
  struct NativeObservation { struct Scope { explicit Scope(NativeObservation &) {} }; };
  template<class Observer>
  static Json RecoverRejectedShared(Fixture &f,Observer &observer)
  {
  auto &w=f.world;auto &mesh=w.GetMeshService();using Owners=CoordinatorPhysicalWriterProbe;
  const auto initial=Owners::DeliveryOwners(w,f.publisher);Json out={{"complete",false},{"stages",Json::array()},{"before_owner",initial}};
  for(unsigned n=0;n<32;++n)
  {
    InTime(f);Json stage={{"before",Report(Capture(f))},{"debt_before",DebtRepairState(f)}};
    stage["publisher_gate_before"]=BootstrapOperands(f,f.publisher);stage["target_gate_before"]=BootstrapOperands(f,f.target);
    stage["data_before"]=DataOperands(f);stage["publisher_peers_before"]=PublisherPeerOperands(f);
    {typename Observer::Scope observed(observer);ConsumeDebtRepairs(f,125);}
    stage["after_debt"]=Report(Capture(f));stage["debt_after"]=DebtRepairState(f);
    UFrameDeadline::Get().BeginFrame(50);
    {typename Observer::Scope observed(observer);
      mesh.RebuildDirtyChunksWithStats(w.GetBlockWorld(),w.GetBlockRegistry(),8,8,true,8,50.0,true);}
    const auto &tick=mesh.GetLastRebuildTickStats();stage["tick"]={{"completed",tick.Completed},{"scheduled",tick.Scheduled},{"sync_rebuilt",tick.SyncRebuilt}};
    const auto state=Capture(f);stage["after_mesh"]=Report(state);
    stage["publisher_gate_after"]=BootstrapOperands(f,f.publisher);stage["target_gate_after"]=BootstrapOperands(f,f.target);
    stage["data_after"]=DataOperands(f);stage["publisher_peers_after"]=PublisherPeerOperands(f);out["stages"].push_back(std::move(stage));
    const auto owner=Owners::DeliveryOwners(w,f.publisher);
    const auto data=DataOperands(f);
    const bool accepted_data=data["target_voxel"]==8&&data["corner_voxel"]==8&&data["corner_record_same"]&&data["corner_voxels_ready"]&&
      data["corner_current"]&&data["corner_inputs_current"]&&data["corner_publication"].get<uint32_t>()>=f.retained_publication;
    out["accepted_data_after_maintenance"]=accepted_data;
    const bool complete=accepted_data&&state.accepted_record&&state.publisher_drawable&&state.publisher_current&&state.target_current&&
      state.target_publication>f.before.target_publication&&(state.target_peer_mask&(1u<<f.face))==0&&state.target_wait==0&&
      (f.selected!=46||state.publisher_coverage>=f.before.target_wait)&&
      owner["incarnation"]==initial["incarnation"]&&owner["world_epoch"]==initial["world_epoch"];
    out["rounds"]=n+1;out["after"]=Report(state);out["after_owner"]=owner;out["debt_after"]=DebtRepairState(f);
    if(complete){out["complete"]=true;break;}
  }
  return out;
  }
  static Json QueryNativeGl()
  {
    const auto &caps=GetActiveRenderBackendCaps();GLint major=0,minor=0;
    glGetIntegerv(GL_MAJOR_VERSION,&major);glGetIntegerv(GL_MINOR_VERSION,&minor);
    const auto *glsl=glGetString(GL_SHADING_LANGUAGE_VERSION);const auto error=glGetError();
    return {{"probed",caps.ProbeCompleted},{"force_cpu",caps.ForceCpuBackends},{"version",caps.GlVersion},
      {"renderer",caps.GlRenderer},{"glsl",glsl?reinterpret_cast<const char *>(glsl):""},
      {"major",major},{"minor",minor},{"query_error",error}};
  }
  static Json RunNative(int selected,LightingMode active_mode)
  {
    Json out={{"schema","b05-original-coverage-native.v1"},{"status","FAIL"},{"selected_case",selected},{"B05_complete",false}};
    try
    {
      Native::Require(Implemented(selected)&&active_mode==LightingMode::Flat,"original actual Flat coverage native profile");
      Regime regime(RegimeFor(selected));Native::Deadline deadline;Fixture f;
      try{Configure(f,selected);}catch(...){out["setup_state"]=Report(Capture(f));out["bootstrap_operands"]=f.bootstrap_operands;throw;}
      out["before"]=Report(f.before);Operation(f);out["first"]=Report(f.first);out["after"]=Report(f.after);
      out["gl"]=QueryNativeGl();out["regime"]=f.regime;out["face_toward_publisher"]=f.face;
      out["delta"]={f.delta.x,f.delta.y,f.delta.z};out["publisher"]={f.publisher.x,f.publisher.y,f.publisher.z};
      out["frame_between"]=f.frame_between;out["prior_publisher_incarnation"]=f.prior_publisher_incarnation;
      out["hot_birth_preserved"]=f.world.GetColumnRecords().ReadBirthSource().Same(f.before_birth);
      const auto *publisher_record=f.world.GetColumnRecords().Find({f.publisher.x,f.publisher.z});
      out["publisher_column_mask"]=publisher_record?int(publisher_record->face_debt_mask):0;
      Native::Require(OperationComplete(f),"actual original coverage/neighbor/vertical effect");out["consumer"]=Finish(f);Native::Require(out["consumer"]["complete"],"actual original coverage consumer/rejection");
      if(Rejected(f))
      {
        NativeObservation observation;out["normal_recovery"]=RecoverRejectedShared(f,observation);
        Native::Require(out["normal_recovery"]["complete"],"actual native current successor and face debt recovery after rejection");
      }
      InTime(f);
      out["physical_seconds"]=Seconds(f);out["profile"]="flat";out["status"]="PASS_SCOPED_ORIGINAL_COVERAGE_NATIVE_FULL_B05_OPEN";
    }
    catch(const std::exception &error){out["exception"]=error.what();}
    return out;
  }
};
}
