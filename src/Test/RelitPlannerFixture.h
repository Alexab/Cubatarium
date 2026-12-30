#pragma once
#include "World/Streaming/ColumnRelitRecordDomain.h"
#include "Test/Native/RelitPlannerCases.h"
#include "Test/FocusRepairLifecycleFixture.h"
#include "World/Streaming/ColumnRecordProducerProtocol.h"
#include "World/Streaming/ColumnFlowExecutor.h"

namespace cutum::relit_planner_fixture
{
using Shared=RelitPlannerCases;using Native=ColumnRecordNativeWriterProbe;using Json=nlohmann::json;
inline ColumnRecordNativeWriterProbe::Json ObserveState(const RelitPlannerCases::Fixture &fixture)
{
  using Json=ColumnRecordNativeWriterProbe::Json;const auto &w=fixture.physical.world;const auto &mesh=w.GetMeshService();const auto &cache=mesh.GetCache();
  Json rows=Json::array();
  for(int cy=-4;cy<=-2;++cy)
  {
    const glm::ivec3 coord(0,cy,0);const auto *chunk=w.GetBlockWorld().GetChunkManager().GetChunk(coord);
    const auto *demand=w.GetRenderDemandStore().Find(coord);const auto published=cache.GetMeshPublishRevs(coord);bool entry=false,signature=false;
    const auto halo=cache.GetPublishedLightHaloState(coord,w.GetBlockWorld(),&entry,&signature);
    Json row={{"cy",cy},{"chunk",chunk!=nullptr},{"incarnation",chunk?chunk->GetIncarnation():0},
      {"field",chunk?chunk->GetLightFieldRevision():0},{"source_geom",mesh.GetChunkMeshRevision(coord)},
      {"publication",cache.GetPublishCount(coord)},{"published_geom",published.geom_rev},{"published_light",published.light_rev},
      {"meshed_light",cache.GetMeshedLightRevision(coord)},{"halo",static_cast<unsigned>(halo)},{"halo_entry",entry},{"halo_signature",signature},
      {"inputs_current",cache.IsPublishedMeshCurrentForInputs(coord,w.GetBlockWorld())},{"slice_current",w.HasCurrentChunkSlicePublication(coord)},
      {"settled",w.HasCurrentChunkSliceLightSettlement(coord)},{"dirty",mesh.IsChunkMeshDirty(coord)},
      {"drawable",mesh.HasDrawableGreedyMesh(coord)},{"satisfying",mesh.HasMeshSatisfyingColumnReady(coord)},
      {"preview",cache.HasProvisionalLightPreview(coord)},{"raa",mesh.IsRemeshAfterApplyPending(coord)},
      {"inflight",mesh.HasInflightMeshBuild(coord)},{"gpu_pending",mesh.IsPendingGpuApply(coord)},
      {"gpu_extract",mesh.IsGpuExtractInFlight(coord)},{"capture_pending",cache.HasPendingCaptureWork(coord)},{"demand",demand!=nullptr}};
    if(demand)row["demand_state"]={{"epoch",demand->world_epoch},{"incarnation",demand->incarnation},
      {"desired_geom",demand->desired_geom_rev},{"published_geom",demand->published_geom_rev},
      {"desired_light",demand->desired_light_rev},{"published_light",demand->published_light_rev},
      {"desired_coverage",demand->desired_coverage_gen},{"published_coverage",demand->published_coverage_gen}};
    rows.push_back(std::move(row));
  }
  const auto &caps=GetActiveRenderBackendCaps();
  return {{"world_address",reinterpret_cast<uintptr_t>(&w)},{"sections",std::move(rows)},{"world_epoch",cache.GetCaptureStore().WorldEpoch()},
    {"lighting_identity",w.GetBlockWorld().GetLightingConfigurationIdentity()},{"authority",kChunkDemandShadow()},
    {"force_cpu",caps.ForceCpuBackends},{"compute",caps.HasCompute},{"ssbo",caps.HasSsbo},{"gl_version",caps.GlVersion}};
}
struct Watch
{
  Shared::Fixture &fixture;std::array<size_t,64> sizes{};size_t attempts{},node_requests{};bool source_before{true};
  static inline Watch *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *w=Active;if(!w)return;if(w->attempts<w->sizes.size())w->sizes[w->attempts]=bytes;++w->attempts;
    auto &p=w->fixture.physical;auto &world=p.world;const auto &store=world.GetColumnRecords();const auto source=store.ReadBirthSource();
    if(bytes==304&&!store.Find({0,0})&&source.has_last&&source.last.column==glm::ivec2(0))
    {
      ++w->node_requests;const auto &origin=source.producer.View();
      w->source_before&=source.Known()&&source.last_producer_valid&&source.ProducerAttemptsUpper().has_value()&&source.last.api==ColumnRecordBirthCell::Raw&&
        origin.world==&world&&origin.owner==&world.GetMeshService()&&origin.input&&origin.source_revision+1==source.revision;
      ColumnRecordProducerProtocol protocol;
      if(origin.kind==ColumnRecordProducerKind::RelitSnapshot&&origin.input)
      {
        const auto &input=*static_cast<const ColumnChunkSnapshot *>(origin.input);protocol.Count(1);protocol.Snapshot(input);
        w->source_before&=p.mode==LightingMode::Full&&input.coord==p.coord&&input.has_drawable&&input.fully_dark&&input.light_field_rev==p.current_light&&
          input.is_dirty==w->fixture.owned_before&&origin.position==p.coord&&origin.light_revision==p.current_light;
      }
      else if(origin.kind==ColumnRecordProducerKind::RelitTerminal&&origin.input)
      {
        const auto &input=*static_cast<const LitApplyColumnInput *>(origin.input);protocol=ColumnRecordProducerProtocol::Input(input);
        w->source_before&=p.mode==LightingMode::Flat&&input.column==glm::ivec2(0)&&input.relit_chunks.size()==1&&input.relit_chunks.front().coord==p.coord&&
          !input.relit_chunks.front().fully_dark&&input.relit_chunks.front().light_field_rev==p.current_light&&origin.position==glm::ivec3(0)&&origin.light_revision==0;
      }
      else w->source_before=false;
      w->source_before&=protocol.known&&origin.protocol==protocol.value&&origin.items==protocol.items;
    }
  }
  struct Scope{explicit Scope(Watch &w){Active=&w;observation::BeforeAttempt=Observe;}~Scope(){observation::BeforeAttempt=nullptr;Active=nullptr;}};
};
inline Json Run(const std::string &kind,const std::string &profile,int prefix)
{
  Json out={{"schema","b03-real-relit-planner-prefix.v1"},{"status","FAIL"},{"case",kind},{"profile",profile},{"prefix",prefix},
    {"G04_complete",false},{"C04_complete",false},{"B03_complete",false}};
  try
  {
    Native::Require((profile=="full"||profile=="flat")&&prefix>=-1&&prefix<64,"finite actual relit planner profile/cutoff");
    Native::Deadline deadline;Shared::Fixture fixture;Shared::Configure(fixture,kind,profile=="full"?LightingMode::Full:LightingMode::Flat);
    const auto &records=fixture.physical.world.GetColumnRecords();
    const auto bound=ColumnRelitRecordDomain::BatchUpper(records,{fixture.physical.coord},{{0,0}},
        kind=="pending",kind=="pending",kind!="partial");
    Native::Require(bound.has_value(),"actual typed planner predecessor");
    out["physical_setup"]=fixture.setup;Watch watch{fixture};bool propagated=false;size_t attempts{},refusals{};
    if(prefix<0){Watch::Scope observed(watch);Shared::Operation(fixture);attempts=watch.attempts;}
    else
    {
      observation::Scope denied(static_cast<size_t>(prefix));Watch::Scope observed(watch);
      try{Shared::Operation(fixture);}catch(const std::bad_alloc &){propagated=true;}
      const auto counts=observation::Snapshot();attempts=counts.attempts;refusals=counts.refusals;
    }
    const auto live_bytes=records.GetAllocationSnapshot().live_bytes;
    Native::Require(live_bytes<=bound->bytes&&watch.node_requests<=bound->keys,
                    "relit pre-admission key and byte bound");
    out["relit_domain"]={{"keys",bound->keys},{"snapshots",bound->snapshots},
      {"calls",bound->calls},{"bytes",bound->bytes},{"live_bytes",live_bytes}};
    out["attempts"]=attempts;out["ordinary_refusals"]=refusals;out["bad_alloc_propagated"]=propagated;
    out["record_node_requests"]=watch.node_requests;out["source_before_node"]=watch.source_before;out["after_operation"]=Shared::Inspect(fixture);
    if(prefix<0)
    {
      Native::Require(attempts<64,"finite original planner allocation membership");Json sizes=Json::array();for(size_t n=0;n<attempts;++n)sizes.push_back(watch.sizes[n]);out["request_sizes"]=sizes;
      Native::Require(watch.node_requests==size_t(kind!="partial"&&!fixture.pending_before),"actual cold or upstream-dominated node boundary");
    }
    else Native::Require(refusals>0&&attempts>=size_t(prefix+1),"real original planner refusal reached");
    const auto birth=fixture.physical.world.GetColumnRecords().ReadBirthSource();Shared::Operation(fixture);out["same_input_retry"]=Shared::Inspect(fixture);
    const auto accepted=fixture.physical.world.GetColumnRecords().ReadBirthSource();Shared::Operation(fixture);out["equivalent_key"]=Shared::Inspect(fixture);
    out["equivalent_birth_unchanged"]=fixture.physical.world.GetColumnRecords().ReadBirthSource().Same(accepted);
    if(prefix<0)Native::Require(accepted.Same(birth),"successful equivalent planner notification declares0");
    Native::Require(watch.source_before&&out["after_operation"]["data_preserved"]&&out["after_operation"]["predecessor_preserved"]&&out["after_operation"]["accepted_owner_preserved"]&&out["same_input_retry"]["complete"]&&out["equivalent_key"]["complete"]&&out["equivalent_birth_unchanged"],"actual planner source/refusal/owner/immutable predecessor/retry");
    auto &world=fixture.physical.world;auto &store=world.GetColumnRecords();const auto before=store.ReadBirthSource();const auto clock=world.GetBlockWorld().GetChunkManager().GetInputRevisionIdentity();const auto strong=clock.use_count();const auto retained_before=observation::Snapshot();bool passive=true;size_t queries=SIZE_MAX;
    {focus_repair_lifecycle_fixture::PassiveRefusalScope denied;for(int n=0;n<8;++n){const auto s=store.ReadBirthSource();passive&=s.Same(before)&&store.IsProducerSourceCurrent(s)&&clock.use_count()==strong;}queries=observation::Snapshot().attempts-retained_before.attempts;}
    const auto retained_after=observation::Snapshot();const bool epoch=retained_before.epoch?retained_before.epoch==retained_after.epoch:!retained_before.live&&!retained_before.blocks&&retained_after.epoch==1;
    const bool retained=epoch&&retained_before.live==retained_after.live&&retained_before.blocks==retained_after.blocks;
    out["passive_requests"]=queries;out["passive_source_and_strong_owners_unchanged"]=passive;out["passive_retained_accounting_unchanged"]=retained;
    Native::Require(passive&&retained&&!queries,"eight planner reads allocate0 and preserve source,strong owners,retained accounting");
    out["consumer"]=Shared::Consume(fixture);Native::Require(out["consumer"]["complete"],"actual current planner successor and terminal pending coverage");
    const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
    out["status"]="PASS_REAL_RELIT_PLANNER_REQUIRES_NATIVE_AND_COMMITTED_G04";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
inline Json WorldIsolation(const std::string &kind,const std::string &profile)
{
  Json out={{"schema","b03-real-world-scoped-relit-ticket.v1"},{"status","FAIL"},
    {"case",kind},{"profile",profile},{"G04_complete",false},{"C04_complete",false},{"B03_complete",false}};
  try
  {
    Native::Require(profile=="full"||profile=="flat","finite actual world-isolation profile");
    Native::Require(kind=="first"||kind=="relight"||kind=="seam"||kind=="promote","finite actual admitted work kind");
    Native::Deadline deadline;UWorld owner(nullptr,nullptr);auto &flow=owner.GetColumnFlowExecutor();
    struct Reset{UColumnFlowExecutor &flow;~Reset(){flow.BindDecideWorld(nullptr);flow.Clear();}} reset{flow};
    flow.BindDecideWorld(nullptr);flow.Clear();Shared::Fixture fixture;
    Shared::Configure(fixture,"current",profile=="full"?LightingMode::Full:LightingMode::Flat);auto &other=fixture.physical.world;
    const glm::ivec2 column(0);const auto work=kind=="first"?ColumnWorkKind::FirstMesh:
      (kind=="relight"?ColumnWorkKind::RelightThenMesh:(kind=="seam"?ColumnWorkKind::RemeshSeam:ColumnWorkKind::PromoteRelight));
    flow.BindDecideWorld(&owner);flow.EnqueueForWorld(owner,column,work,70);ColumnWorkItem before;
    const bool admitted=flow.Scheduler().GetLiveTicket(column,before)&&before.kind==work&&flow.Scheduler().LiveCount()==1;
    out["actual_owner_admitted"]=admitted;Native::Require(admitted,"real first-world EnqueueForWorld admitted one executable ticket");
    const auto birth=owner.GetColumnRecords().ReadBirthSource();bool queries=true;size_t query_requests=SIZE_MAX;
    const auto count=observation::Snapshot().attempts;
    {
      focus_repair_lifecycle_fixture::PassiveRefusalScope denied;
      for(int n=0;n<8;++n)queries&=flow.HasTicketForWorld(owner,column,work)&&flow.HasRepairTicketForWorld(owner,column)&&
        !flow.HasTicketForWorld(other,column,work)&&!flow.HasRepairTicketForWorld(other,column);
      query_requests=observation::Snapshot().attempts-count;
    }
    out["scoped_queries_complete"]=queries;out["query_requests"]=query_requests;
    Shared::Operation(fixture);out["admission"]=Shared::Inspect(fixture);out["consumer"]=Shared::Consume(fixture);
    ColumnWorkItem after;const bool same_ticket=flow.Scheduler().GetLiveTicket(column,after)&&
      before.column==after.column&&before.kind==after.kind&&before.priority==after.priority&&before.cy==after.cy&&
      before.scan_full_focus==after.scan_full_focus&&before.generation==after.generation&&flow.Scheduler().LiveCount()==1;
    out["owner_ticket_and_source_preserved"]=same_ticket&&owner.GetColumnRecords().ReadBirthSource().Same(birth);
    flow.RetireWorld(&other);const bool foreign_retirement=flow.HasTicketForWorld(owner,column,work)&&flow.HasRepairTicketForWorld(owner,column);
    flow.BindDecideWorld(&other);const bool replacement_cleared=!flow.Scheduler().LiveCount()&&
      !flow.HasRepairTicketForWorld(owner,column)&&!flow.HasRepairTicketForWorld(other,column);
    flow.EnqueueForWorld(other,column,work,70);const bool new_owner=flow.HasTicketForWorld(other,column,work)&&
      flow.HasRepairTicketForWorld(other,column)&&!flow.HasRepairTicketForWorld(owner,column);
    flow.RetireWorld(&owner);const bool old_retirement=flow.HasTicketForWorld(other,column,work);
    flow.RetireWorld(&other);const bool own_retirement=!flow.Scheduler().LiveCount()&&!flow.HasRepairTicketForWorld(other,column);
    out["lifecycle"]={{"foreign_retirement_preserved",foreign_retirement},{"replacement_cleared",replacement_cleared},
      {"new_owner_admitted",new_owner},{"old_retirement_preserved",old_retirement},{"own_retirement_cleared",own_retirement}};
    const bool unchanged=out["admission"]["complete"]&&out["admission"]["data_preserved"]&&out["admission"]["predecessor_preserved"]&&
      !out["admission"]["dirty"].get<bool>()&&out["admission"]["publish_progress"]==0&&out["consumer"]["complete"];
    Native::Require(queries&&!query_requests&&out["owner_ticket_and_source_preserved"]&&foreign_retirement&&replacement_cleared&&
      new_owner&&old_retirement&&own_retirement&&unchanged,"same-XZ foreign ticket cannot change current publication or its real owner");
    out["status"]="PASS_ACTUAL_WORLD_SCOPED_RELIT_TICKET_NOT_FULL_G04";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
inline Json Diagnose(const std::string &kind,const std::string &profile)
{
  Json out={{"schema","b03-relit-planner-state-diagnostic.v1"},{"status","OBSERVED_NOT_ACCEPTED"},{"case",kind},{"profile",profile}};
  try
  {
    Native::Require(profile=="full"||profile=="flat","actual diagnostic profile");Native::Deadline deadline;Shared::Fixture fixture;
    Shared::Configure(fixture,kind,profile=="full"?LightingMode::Full:LightingMode::Flat);out["physical_setup"]=fixture.setup;
    out["before"]=ObserveState(fixture);Shared::Operation(fixture);out["admission"]=Shared::Inspect(fixture);out["after"]=ObserveState(fixture);
    out["consumer"]=Shared::Consume(fixture);out["consumer_state"]=ObserveState(fixture);
  }
  catch(const std::exception &e){out["exception"]=e.what();}
  return out;
}

}
