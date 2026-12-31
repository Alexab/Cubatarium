#pragma once
#include "World/Streaming/BoundaryOwnerDomain.h"
#include "World/Streaming/ColumnWorldPass.h"
#include "World/Lighting/RelightResultInstall.h"
#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Streaming/ColumnDirectFlow.h"
#include "Test/CoordinatorCoverageWriterFixture.h"

namespace cutum
{
namespace boundary_ingress_observation
{
struct Witness
{
  UWorld *world{};
  glm::ivec3 target{},west{};
  size_t reads{},attempt_reads{};
  std::array<size_t,4096> request_sizes{};
  uint64_t attempted_peer{},actual_west{},actual_east{};
  bool wrong_peer{};
};
inline thread_local Witness *Active=nullptr;
inline void Read(size_t bytes) noexcept
{
  auto *w=Active;if(!w)return;
  if(w->reads<w->request_sizes.size())w->request_sizes[w->reads]=bytes;
  ++w->reads;
  const auto *r=w->world->GetRenderDemandStore().Find(w->target);
  if(!r||(r->overlay_repair_attempted_mask&1u)==0)return;
  ++w->attempt_reads;w->attempted_peer=r->overlay_repair_peer_incarnation[0];
  const auto &chunks=w->world->GetBlockWorld().GetChunkManager();
  const auto *west=chunks.GetChunk(w->west);
  const auto *east=chunks.GetChunk(w->target+glm::ivec3(1,0,0));
  w->actual_west=west?west->GetIncarnation():0;
  w->actual_east=east?east->GetIncarnation():0;
  w->wrong_peer=w->wrong_peer||!west||w->attempted_peer!=w->actual_west;
}
struct Scope
{
  void (*prior)(size_t) noexcept=observation::BeforeAttempt;
  Witness *previous=Active;
  explicit Scope(Witness &w){Active=&w;observation::BeforeAttempt=&Read;}
  ~Scope(){observation::BeforeAttempt=prior;Active=previous;}
};
}
inline CoordinatorCoverageWriterProbe::Json
CoordinatorCoverageWriterProbe::RunBoundaryIngress(const std::string &kind,int prefix)
{
  const bool sync_case=kind=="approach-sync";
  const bool active=kind=="approach-active";
  const bool approach=sync_case||active||kind=="approach"||kind=="approach-missing";
  const bool positive=sync_case||active||kind=="approach"||kind=="sea";
  Json out={{"schema","m05-c04-real-boundary-ingress.v1"},{"status","FAIL"},{"case",kind},{"prefix",prefix},
    {"stage","entry"},{"C04_complete",false},{"M05_complete",false},{"N14_complete",false}};
  const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
  try
  {
    Native::Require(sync_case||active||kind=="approach"||kind=="approach-missing"||kind=="sea"||kind=="sea-outside","finite physical ingress membership");
    Native::Require(prefix>=-1&&(prefix<0||positive),"real ordinary refusals only for positive ingress cases");
    Regime regime(approach?2:0);Native::Deadline deadline;Fixture f;auto &w=f.world;
    auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();auto &owner=Owner(w);
    const glm::ivec3 target(0),west(-1,0,0),east(1,0,0),corner(2,2,2);
    constexpr int west_face=0;const uint8_t west_bit=1u;
    w.ProceduralTemplate.MinHeight=-128;w.ProceduralTemplate.MaxHeight=47;
    w.ProceduralTemplate.SeaLevel=kind=="sea-outside"?-100:0;
    w.BlockWorld.SetVerticalProfile({-128,47,w.ProceduralTemplate.SeaLevel});w.SetSpawnPoint({8,8,8});w.SetRenderDistanceChunks(1);
    {
      auto defs=std::make_shared<UBlockDefinitionStorage>();BlockDefinition stone;stone.Name="stone";stone.Physics=BlockPhysicsProfile::Solid();
      defs->ReplaceAll({{8,stone}},{{"stone",8}});w.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,defs);
      w.BlockWorld.SetFluidDefinitions(defs.get());
    }
    w.BlockWorld.SetKnownOpenSkyAbsentQuery([west](glm::ivec3 coord){return coord!=west;});
    RenderSettings settings;settings.Lighting=LightingMode::Flat;settings.LightingModeExplicit=true;
    settings.AsyncMeshing=false;settings.GpuPackedMeshing=false;settings.FrustumCulling=false;w.SetRenderSettings(settings);
    // Real empty neighbors first;callbacks are installed before solid target,
    // leading debt and peer publication. No record/mask is erased to force cold.
    for(int y=-2;y<=2;++y)for(int z=-2;z<=2;++z)for(int x=-2;x<=2;++x)
    {const auto block=glm::ivec3(x,y,z)*16+glm::ivec3(8);w.BlockWorld.SetBlock(block,8);w.BlockWorld.SetBlock(block,0);}
    w.GetLightingPipeline().FillAllLoadedChunks(w.BlockWorld);
    for(int y=-2;y<=2;++y)for(int z=-2;z<=2;++z)for(int x=-2;x<=2;++x)Publish(f,{x,y,z});
    CoordinatorPhysicalWriterProbe::Install(w);
    std::array<glm::ivec3,8> leading{};
    if(approach)
    {
      for(size_t n=0;n<leading.size();++n)
      {
        leading[n]={10+int(n)*3,0,10};Plane(w,leading[n]);
      }
      w.GetLightingPipeline().FillAllLoadedChunks(w.BlockWorld);
      for(auto coord:leading){Publish(f,coord);cache.NoteFaceDebt(coord);}
      if(positive){Plane(w,west);w.GetLightingPipeline().FillAllLoadedChunks(w.BlockWorld);Publish(f,west);}
      else{Plane(w,east);w.GetLightingPipeline().FillAllLoadedChunks(w.BlockWorld);Publish(f,east);}
    }
    auto read_boundary = [&]()
    {
      const auto input=BoundaryOwnerDomain::Read(w,target,west_face,west,8);
      Native::Require(input.has_value()&&input->coordinator==&owner,"actual boundary owner");
      const auto &v=*input;
      return Json{{"epoch",v.epoch},{"queue_epoch",v.queue_epoch},{"peer",v.peer_incarnation},
        {"target",v.target_incarnation},{"coverage",{v.desired,v.published}},
        {"attempt",{v.mask,v.attempted,v.attempted_peer,v.attempted_coverage}},
        {"retained",{v.retained.dependencies,v.retained.stale,v.retained.demand,v.retained.queued,
                      v.retained.membership,v.retained.seams}},{"entries",v.retained.Entries().value()},
        {"drain",{v.drain.attempts,v.drain.transient_fronts,v.peer_light_notes,v.peer_record_calls}},
        {"scan",{v.scan_columns,v.scan_sections,v.scan_neighbors,v.healed}},
        {"callback",{v.horizontal,v.vertical,v.coalesce_calls,v.seam_sections}}};
    };
    if(prefix<0)
    {
      Native::Require(!BoundaryOwnerDomain::Read(w,target,6,west,8)&&
                      !BoundaryOwnerDomain::Read(w,{INT_MIN,0,0},0,west,8),"invalid face or wrapped peer");
      out["boundary"]["previous"]=read_boundary();
    }
    const auto *old_west=w.BlockWorld.GetChunkManager().GetChunk(west);
    const auto old_west_incarnation=old_west?old_west->GetIncarnation():0;
    w.BlockWorld.GetChunkManager().RemoveChunk(west);
    Plane(w,target);w.BlockWorld.SetBlock(corner*16+glm::ivec3(8),8);
    w.GetLightingPipeline().FillAllLoadedChunks(w.BlockWorld);Publish(f,corner);Publish(f,target);
    out["setup"]={{"capture_policy_baked",cache.GetCaptureStore().LightInputsPolicy()==MeshLightInputs::Baked},
      {"west_present",w.BlockWorld.GetChunkManager().GetChunk(west)!=nullptr},
      {"west_known_air_absent",ChunkMeshSnapshot::IsAbsentOpenSkyChunk(w.BlockWorld,west)},
      {"target_drawable",mesh.HasDrawableGreedyMesh(target)},
      {"target_overlay_west",cache.HasActiveBoundaryOverlayFace(target,west_face)}};
    Native::Require(out["setup"]["capture_policy_baked"]&&!out["setup"]["west_known_air_absent"],"actual Baked capture with unknown absent west");
    Native::Require(mesh.HasDrawableGreedyMesh(target)&&cache.HasActiveBoundaryOverlayFace(target,west_face),"actual target publication carries missing-west overlay");
    if(prefix<0)out["boundary"]["absent"]=read_boundary();
    if(positive||!approach)
    {Plane(w,west);w.GetLightingPipeline().FillAllLoadedChunks(w.BlockWorld);}
    if(approach&&positive&&w.RequiresLightingLitGate())
    {
      // The desktop backend can select Full even when the scene requested
      // Flat. Full::FillAllLoadedChunks does not run the light solver.
      const auto catalog=w.GetBlockRegistry().GetDefinitionsCatalogSnapshot();
      const bool prior=w.BlockWorld.HasCompleteLightSamplingCalculation(target,catalog);
      const bool settled=w.HasCurrentChunkSliceLightSettlement(target);
      out["full"]={{"prior",prior},{"settled_before",settled}};
      Native::Require(!prior&&!settled,"west replacement still requires actual Full light calculation");
      RelightJobSpec spec;spec.min_world_y=w.ProceduralTemplate.MinHeight;
      spec.max_world_y=w.ProceduralTemplate.MaxHeight;
      auto snapshot=UChunkRelightSnapshot::CaptureSections(w.BlockWorld,spec,{target});
      snapshot.SetInputCatalog(catalog);
      const auto computed=snapshot.Compute(w.GetBlockRegistry());
      auto &proof=out["full"];
      proof["inputs"]=computed.inputs_complete;
      proof["outputs"]=computed.chunks.size();
      proof["reads"]=computed.read_set.size();
      const auto *currentWest=w.BlockWorld.GetChunkManager().GetChunk(west);
      Native::Require(currentWest&&currentWest->GetIncarnation()!=old_west_incarnation,"replacement west input");
      bool peer=false;
      for(const auto &stamp:computed.read_set)
        if(stamp.coord==west&&stamp.incarnation==currentWest->GetIncarnation())
          peer=true;
      proof["peer"]=peer;
      Native::Require(peer&&computed.inputs_complete&&computed.chunks.size()==1,
                      "actual current west in Full light inputs");
      InstallComputedLight(w.BlockWorld,computed.chunks.front(),true,true);
      proof["recorded"]=w.BlockWorld.RecordLightCalculation(computed,catalog);
      Native::Require(proof["recorded"]==1&&w.BlockWorld.HasCompleteLightSamplingCalculation(target,catalog),
                      "Full target light and padded sampling installed");
      w.NoteChunkSliceLightCalculationSettled(target);
      proof["settled"]=w.HasCurrentChunkSliceLightSettlement(target);
      Native::Require(proof["settled"],"Full target settlement before coordinator");
    }
    w.SetColumnEmergeState({corner.x,0,corner.z},ColumnEmergeState::VoxelsReady);
    const auto *retained=w.GetColumnRecords().Find({corner.x,corner.z});
    const auto corner_publication=cache.GetPublishCount(corner);
    const auto target_publication=cache.GetPublishCount(target);
    const auto *target_record=w.GetColumnRecords().Find({target.x,target.z});
    const auto world_epoch=cache.GetCaptureStore().WorldEpoch();
    const auto target_incarnation=w.BlockWorld.GetChunkManager().GetChunk(target)->GetIncarnation();
    auto capture=[&]()
    {
      const auto *r=w.GetRenderDemandStore().Find(target);const auto *peer=w.BlockWorld.GetChunkManager().GetChunk(west);
      const auto *opposite=w.BlockWorld.GetChunkManager().GetChunk(east);
      size_t target_index=0;bool found=false;
      for(auto coord:owner.PendingFaceDebtRepairs_){if(coord==target){found=true;break;}++target_index;}
      bool queue_integrity=owner.PendingFaceDebtRepairs_.size()==owner.PendingFaceDebtRepairSet_.size();
      for(auto coord:owner.PendingFaceDebtRepairSet_)queue_integrity=queue_integrity&&std::count(owner.PendingFaceDebtRepairs_.begin(),owner.PendingFaceDebtRepairs_.end(),coord)==1;
      const bool data=w.BlockWorld.GetBlock({8,8,8})==8&&w.BlockWorld.GetBlock(corner*16+glm::ivec3(8))==8&&
        (!peer||w.BlockWorld.GetBlock(west*16+glm::ivec3(8,8,8))==8);
      return Json{{"target_drawable",mesh.HasDrawableGreedyMesh(target)},{"west_drawable",mesh.HasDrawableGreedyMesh(west)},
        {"east_drawable",mesh.HasDrawableGreedyMesh(east)},{"west_present",peer!=nullptr},{"west_incarnation",peer?peer->GetIncarnation():0},
        {"east_incarnation",opposite?opposite->GetIncarnation():0},{"old_west_incarnation",old_west_incarnation},
        {"target_overlay_west",cache.HasActiveBoundaryOverlayFace(target,west_face)},
        {"attempt_mask",r?int(r->overlay_repair_attempted_mask):0},{"attempt_peer_incarnation",r?r->overlay_repair_peer_incarnation[west_face]:0},
        {"target_coalesced",owner.SeaSeamRemeshCoalesceCols.count(target)!=0},{"coalesced_count",owner.SeaSeamRemeshCoalesceCols.size()},
        {"target_dirty",mesh.IsChunkMeshDirty(target)},{"target_raa",mesh.IsRemeshAfterApplyPending(target)},
        {"target_live",mesh.HasInflightMeshBuild(target)||mesh.IsPendingGpuApply(target)||cache.HasPendingCaptureWork(target)},
        {"target_current",w.HasCurrentChunkSlicePublication(target)},{"target_publication",cache.GetPublishCount(target)},
        {"target_revision",mesh.GetChunkMeshRevision(target)},{"target_queued",owner.PendingFaceDebtRepairSet_.count(target)!=0},
        {"target_queue_index",found?target_index:SIZE_MAX},{"queue_size",owner.PendingFaceDebtRepairs_.size()},
        {"queue_integrity",queue_integrity},{"world_epoch",cache.GetCaptureStore().WorldEpoch()},
        {"target_incarnation",w.BlockWorld.GetChunkManager().GetChunk(target)->GetIncarnation()},
        {"target_record_preserved",!target_record||w.GetColumnRecords().Find({target.x,target.z})==target_record},
        {"data_preserved",data},{"independent_record_preserved",w.GetColumnRecords().Find({corner.x,corner.z})==retained},
        {"independent_publication_preserved",cache.GetPublishCount(corner)==corner_publication}};
    };
    owner.BeginFrame(w.GetProceduralSettings(),0.0f,1,16.0);
    if(prefix<0)out["boundary"]["input"]=read_boundary();
    out["before"]=capture();out["focus"]={w.GetPreferredLoadFocusBlock().x,w.GetPreferredLoadFocusBlock().y,w.GetPreferredLoadFocusBlock().z};
    if(approach)
    {
      Native::Require(out["before"]["target_queued"]&&out["before"]["target_queue_index"].get<size_t>()>=8,"real eight earlier queue owners precede target admission");
      Native::Require(out["before"]["attempt_mask"]==0,"no fixture-set or prior target repair attempt");
      Native::Require(positive?(out["before"]["west_present"]&&out["before"]["west_drawable"]):(out["before"]["east_drawable"]&&!out["before"]["west_present"]),"actual retained/new peer or opposite-only negative input");
    }
    else Native::Require(!mesh.HasDrawableGreedyMesh(west),"actual sea publisher has no prior drawable publication");
    out["stage"]="preconditions_verified";size_t attempts=0,refusals=0;bool propagated=false;
    ColumnDirectFlow::Witness direct;
    boundary_ingress_observation::Witness witness;witness.world=&w;witness.target=target;witness.west=west;
    {
      observation::Scope measured(prefix<0?SIZE_MAX:static_cast<size_t>(prefix));
      boundary_ingress_observation::Scope read_only(witness);
      UFrameDeadline::Get().BeginFrame(50);
      try
      {
        if(approach){ColumnDirectFlow::Scope watch(direct);StreamingPressureCaps pressure;owner.TickMeshEmerge(w,pressure);}
        else Publish(f,west);
      }
      catch(const std::bad_alloc &){propagated=true;}
      attempts=observation::State.attempts;refusals=observation::State.refusals;
    }
    if(prefix<0)out["boundary"]["result"]=read_boundary();
    if(approach&&prefix<0)
    {
      Native::Require(direct.valid&&direct.ticks==1&&direct.limit,"one priced coordinator tick");
      const auto &v=*direct.limit;
      out["direct_flow"]={{"cells",v.cells},{"slices",v.slices},{"lanes",v.lanes},
        {"actual",direct.requests},{"keys",v.keys},{"calls",v.calls},{"nodes",v.nodes},{"bytes",v.bytes}};
    }
    Native::Require(witness.reads<witness.request_sizes.size()&&witness.reads==attempts,"complete real ordinary request sequence");
    out["request_sizes"]=Json::array();for(size_t n=0;n<witness.reads;++n)out["request_sizes"].push_back(witness.request_sizes[n]);
    out["ordinary_refusals"]=refusals;out["bad_alloc_propagated"]=propagated;
    out["transient_witness"]={{"reads",witness.reads},{"attempt_reads",witness.attempt_reads},
      {"attempted_peer",witness.attempted_peer},{"actual_west",witness.actual_west},
      {"actual_east",witness.actual_east},{"wrong_peer",witness.wrong_peer}};
    out["after"]=capture();out["attempts"]=attempts;out["physical_seconds"]=Seconds(f);InTime(f);out["stage"]="operation_completed";
    if(prefix>=0)
    {
      const auto &a=out["after"];
      out["publisher_owner_after_refusal"]=CoordinatorPhysicalWriterProbe::DeliveryOwners(w,west);
      const bool owner_survives=a["target_queued"]||a["target_dirty"]||a["target_raa"]||a["target_live"]||a["target_current"];
      Native::Require(refusals>0&&owner_survives&&a["queue_integrity"]&&a["data_preserved"]&&a["target_record_preserved"]&&
        a["independent_record_preserved"]&&a["independent_publication_preserved"]&&a["world_epoch"]==world_epoch&&a["target_incarnation"]==target_incarnation,
        "actual refusal preserves data,identity,queue integrity and executable repair owner");
      unsigned rounds=0;bool complete=false;
      for(;rounds<8;++rounds)
      {
        InTime(f);UFrameDeadline::Get().BeginFrame(50);owner.BeginFrame(w.GetProceduralSettings(),0.0f,1,16.0);
        ConsumeDebtRepairs(f,125);
        mesh.RebuildDirtyChunksWithStats(w.BlockWorld,*w.BlockRegistry,8,8,true,8,50.0,true);
        const auto c=capture();
        complete=c["target_current"]&&c["target_publication"].get<uint32_t>()>target_publication&&!c["target_overlay_west"]&&
          c["data_preserved"]&&c["target_record_preserved"]&&c["independent_record_preserved"]&&c["independent_publication_preserved"]&&
          c["queue_integrity"]&&(approach||(mesh.HasDrawableGreedyMesh(west)&&w.HasCurrentChunkSlicePublication(west)));
        out["consumer"]=c;if(complete){++rounds;break;}
      }
      out["recovery_rounds"]=rounds;out["recovery_complete"]=complete;
      out["publisher_owner_after_recovery"]=CoordinatorPhysicalWriterProbe::DeliveryOwners(w,west);
      out["physical_seconds"]=Seconds(f);InTime(f);
      Native::Require(complete,"normal bounded consumers recover real ingress after allocation refusal without producer replay");
      out["status"]="PASS_ACTUAL_INGRESS_REFUSAL_OWNER_AND_NORMAL_RECOVERY_C04_OPEN";return out;
    }
    Native::Require(!propagated&&refusals==0,"ordinary positive ingress has no allocation refusal");
    out["publication_inputs"]={{"forced_cpu",caps.ForceCpuBackends},
      {"ready",mesh.HasMeshSatisfyingColumnReady(target)},{"preview",cache.HasProvisionalLightPreview(target)},
      {"gpu_apply",mesh.IsPendingGpuApply(target)},{"gpu_extract",mesh.IsGpuExtractInFlight(target)},
      {"capture",cache.HasPendingCaptureWork(target)},{"lit_gate",w.RequiresLightingLitGate()},
      {"inputs",cache.IsPublishedMeshCurrentForInputs(target,w.GetBlockWorld())}};
    bool branch=false;
    if(approach&&positive)
      branch=out["after"]["target_coalesced"]&&witness.attempt_reads>0&&!witness.wrong_peer&&
        witness.attempted_peer==out["after"]["west_incarnation"];
    else if(approach)
      branch=!out["after"]["target_coalesced"]&&witness.attempt_reads==0&&(out["after"]["attempt_mask"].get<unsigned>()&west_bit)==0&&out["after"]["target_queued"];
    else branch=out["after"]["target_coalesced"].get<bool>()==positive;
    out["branch_gate"]=branch;
    Native::Require(out["after"]["data_preserved"]&&out["after"]["independent_record_preserved"]&&out["after"]["independent_publication_preserved"],"real accepted data and independent predecessor survive ingress");
    if(!branch){out["status"]="FAIL_ACTUAL_BOUNDARY_INGRESS_EFFECT";return out;}
    if(positive)
    {
      const bool owned=mesh.IsChunkMeshDirty(target)||mesh.IsRemeshAfterApplyPending(target)||mesh.HasInflightMeshBuild(target)||w.HasCurrentChunkSlicePublication(target);
      Native::Require(owned,"actual admitted repair or already current physical successor");
      for(int tick=0;tick<8&&!w.HasCurrentChunkSlicePublication(target);++tick)
      {InTime(f);UFrameDeadline::Get().BeginFrame(50);mesh.RebuildDirtyChunksWithStats(w.BlockWorld,*w.BlockRegistry,8,8,true,8,50.0,true);}
      out["consumer"]=capture();Native::Require(out["consumer"]["target_current"]&&cache.GetPublishCount(target)>target_publication,"real normal mesh consumer installs current successor");
    }
    else out["consumer"]={{"expected_pending",true},{"synthetic_completion",false}};
    if(sync_case)
    {
      using Pass=ColumnWorldPass;
      using Source=Pass::Source;
      const bool full=w.RequiresLightingLitGate();
      const auto &store=w.GetColumnRecords();
      const auto maintenance=Pass::Direct(store,Source::Maintenance,32);
      const auto repair=Pass::Direct(store,Source::Repair,7,3,4);
      const auto begin=Pass::Direct(store,Source::Begin,0,3);
      const auto place=Pass::Direct(store,Source::Placement);
      const auto sky=Pass::Sync(store,-17,16,false,true);
      Native::Require(maintenance&&repair&&begin&&place&&sky&&
          !Pass::Direct(store,Source::Maintenance,UINT64_MAX)&&
          !Pass::Direct(store,Source::Repair,UINT64_MAX,1,1)&&
          !Pass::Direct(store,Source::Repair,0,0,INT_MAX)&&
          !Pass::Direct(store,Source::Begin,0,UINT64_MAX)&&
          !Pass::Sync(store,10,9,true,false)&&
          !Pass::Sync(store,INT_MIN,INT_MAX,true,true),"world pass extremes");
      out["world_direct"]={{"maintenance",maintenance->calls},{"repair",repair->calls},
        {"repair_jobs",repair->submissions},{"begin",begin->calls},{"place",place->calls},
        {"sky",sky->sections}};
      const glm::ivec3 cell(4,-8,4);
      w.BlockWorld.SetBlock(cell,8);
      w.ProceduralTemplate.AsyncRelight=false;
      if(full)
      {
        w.NotePendingLightBeforeMesh(target,-16,-1,"sync_handoff");
        Native::Require(w.IsPendingLightBeforeMesh(glm::ivec2(0)),"current pending input");
      }
      const auto before=store.ReadBirthSource();
      Pass::Witness observed;
      int drained=0;
      {
        Pass::Scope watching(observed);
        if(full)drained=w.DrainIdleFocusPendingLightSync(target,0,1);
        else w.RelightTerrainColumn(0,0,-64,47,true,true,true);
      }
      const auto after=store.ReadBirthSource();
      Native::Require(observed.sync&&observed.valid&&observed.solves==1&&observed.chunks&&
          drained==int(full)&&before.TypedNodesUpper()&&after.TypedNodesUpper()&&
          before.ProducerAttemptsUpper()&&after.ProducerAttemptsUpper(),"actual sync handoff");
      const auto &price=*observed.sync;
      out["sync"]={{"full",full},{"drained",drained},{"chunks",observed.chunks},
        {"sections",price.sections},{"calls",price.calls},{"keys",price.keys},
        {"nodes",price.nodes},{"bytes",price.bytes},{"retained",price.retained},
        {"before",*before.TypedNodesUpper()},{"after",*after.TypedNodesUpper()},
        {"declarations",*after.ProducerAttemptsUpper()-*before.ProducerAttemptsUpper()}};
      Native::Require(observed.chunks<=price.sections&&*after.TypedNodesUpper()<=price.nodes&&
          *after.ProducerAttemptsUpper()-*before.ProducerAttemptsUpper()<=price.calls&&
          w.BlockWorld.GetBlock(cell)==8,"sync planner bounds and terrain retained");
    }
    if(active)
    {
      // The first pass accepted the repaired target. Add fresh solid
      // geometry in an empty section directly below the focus for pass two.
      const auto focus=UChunkManager::WorldToChunk(w.GetPreferredLoadFocusBlock());
      const glm::ivec3 below(focus.x,focus.y-1,focus.z);
      const auto origin=RepairChunkBlockOrigin(below);
      Native::Require(origin&&!mesh.HasDrawableGreedyMesh(below),"empty underfoot predecessor");
      w.BlockWorld.SetBlock(*origin+glm::ivec3(8),8);
      w.GetLightingPipeline().FillAllLoadedChunks(w.BlockWorld);
      Native::Require(cache.HoldSoftDeferFirstMesh(below),"underfoot first mesh held");
      w.AdvanceStreamingFrameEpoch();
      owner.BeginFrame(w.GetProceduralSettings(),0.0f,1,16.0);
      UFrameDeadline::Get().BeginFrame(50);
      ColumnDirectFlow::Witness second;
      {ColumnDirectFlow::Scope watch(second);StreamingPressureCaps pressure;owner.TickMeshEmerge(w,pressure);}
      Native::Require(second.valid&&second.ticks==1&&second.limit,"priced underfoot repair tick");
      const auto &v=*second.limit;
      out["active"]={{"cells",v.cells},{"slices",v.slices},{"lanes",v.lanes},
        {"actual",second.requests},{"keys",v.keys},{"calls",v.calls},{"nodes",v.nodes},{"bytes",v.bytes},
        {"solid",w.BlockWorld.GetBlock(*origin+glm::ivec3(8))==8}};
      Native::Require(second.requests[ColumnDirectFlow::Single]>0&&out["active"]["solid"],
                      "nonzero actual underfoot request and retained solid");
    }
    out["physical_seconds"]=Seconds(f);InTime(f);out["status"]="PASS_ACTUAL_BOUNDARY_INGRESS_AND_NORMAL_CONSUMER_C04_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
