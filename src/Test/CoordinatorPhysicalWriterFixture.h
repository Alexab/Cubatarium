#pragma once
#include "World/Streaming/ColumnCoordinatorRecordDomain.h"
#include "Test/Native/CoordinatorPhysicalWriterCases.h"

namespace cutum::coordinator_physical_writer_fixture
{
using Shared=CoordinatorPhysicalWriterProbe;
using Json=nlohmann::json;
struct Witness
{
  UWorld &world;UColumnRecordStore &records;UChunkEmergeCoordinator &owner;uint64_t epoch{};
  std::array<size_t,8192> sizes{};size_t attempts{},nodes{};bool semantic{true};
  std::array<ColumnRecordProducerKind,64> origins{};
  static inline Witness *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *w=Active;if(!w)return;if(w->attempts<w->sizes.size())w->sizes[w->attempts]=bytes;++w->attempts;
    if(bytes!=304)return;
    const auto source=w->records.ReadBirthSource();
    if(!source.has_last||w->records.Find(source.last.column))return;
    const auto &p=source.producer.View();if(w->nodes<w->origins.size())w->origins[w->nodes]=p.kind;++w->nodes;
    const auto *chunk=w->world.GetBlockWorld().GetChunkManager().GetChunk(p.position);
    w->semantic&=source.Known()&&source.last_producer_valid&&source.ProducerAttemptsUpper().has_value()&&
        p.kind>=ColumnRecordProducerKind::CoordinatorSoftHeld&&p.kind<=ColumnRecordProducerKind::CoordinatorNeighborDebt&&
        p.world==&w->world&&p.input&&p.owner==&w->owner&&p.items==1&&p.protocol&&p.epoch==w->epoch&&
        source.last.column==glm::ivec2(p.position.x,p.position.z)&&p.frame==source.frame&&p.input_revision==source.input_revision&&
        chunk&&p.incarnation==chunk->GetIncarnation()&&p.light_revision==chunk->GetLightFieldRevision()&&p.source_revision+1==source.revision;
  }
  struct Scope
  {
    explicit Scope(Witness &w){Active=&w;observation::BeforeAttempt=Observe;}
    ~Scope(){observation::BeforeAttempt=nullptr;Active=nullptr;}
  };
};
inline Json Run(int selected,int prefix)
{
  Json out={{"schema","b05-original-physical-allocation-operation.v1"},{"status","FAIL"},{"selected_case",selected},{"selected_prefix",prefix},{"B05_complete",false}};
  try
  {
    Shared::Native::Require(Shared::Implemented(selected)&&prefix>=-1,"original physical membership and registered refusal prefix");
    out["storage_layout"]=Shared::StorageLayout();
    Shared::Regime regime(selected==5||selected==6);Shared::Native::Deadline deadline;Shared::Fixture f;Shared::Configure(f,selected);
    auto &world=f.physical.world;auto &owner=const_cast<UWorldStreaming *>(world.GetStreamingService())->GetEmergeCoordinator();
    if(prefix<0)
    {
      using Cell=MemberCallbackCell;
      const auto source=world.GetStreamingService()->GetEmergeCoordinator().ReadRecordDomain(world);
      const auto limit=source.Upper(selected==2?Cell::SoftHeld:Cell::LitCommitted,f.physical.coord);
      if(bool(limit)!=(selected!=3))throw std::runtime_error("coordinator world or callback binding");
      out["record_domain"]={{"installed",source.installed},{"calls",limit?limit->calls:0},
                            {"keys",limit?limit->keys:0},{"bytes",limit?limit->bytes:0}};
    }
    Witness watch{world,world.GetColumnRecords(),owner,world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch()};
    const auto started=std::chrono::steady_clock::now();
    const auto before_owner=Shared::RefusalOwners(f);bool propagated=false;size_t refusals=0;
    if(prefix<0){Witness::Scope observed(watch);Shared::Operation(f);}
    else
    {
      {observation::Scope denied(static_cast<size_t>(prefix));Witness::Scope observed(watch);
        try{Shared::Operation(f);}catch(const std::bad_alloc &){propagated=true;}}
      const auto counts=observation::Snapshot();refusals=counts.refusals;
      out["attempts"]=watch.attempts;out["ordinary_refusals"]=refusals;out["bad_alloc_propagated"]=propagated;
      out["request_sizes"]=Json::array();for(size_t n=0;n<std::min(watch.attempts,watch.sizes.size());++n)out["request_sizes"].push_back(watch.sizes[n]);
      out["refusal_operation"]=Shared::Inspect(f);out["refusal_owner"]=Shared::RefusalOwners(f);out["before_owner"]=before_owner;
      const auto &s=out["refusal_operation"];const auto &owner_state=out["refusal_owner"];
      out["accepted_before_retry"]=s["data_preserved"]&&s["accepted_record_preserved"]&&s["other_y_debt_preserved"]&&s["predecessor_preserved"]&&
        owner_state["accepted_work_owned"]&&owner_state["incarnation"]==before_owner["incarnation"]&&owner_state["world_epoch"]==before_owner["world_epoch"]&&
        (selected!=2||bool(s["light_repair_preserved"]));
      Shared::Native::Require(refusals>0&&out["accepted_before_retry"],"actual refusal and accepted physical data/debt/identity/owner before retry");
      out["recovery_rounds"]=Shared::RecoverRefusal(f);out["recovery_owner"]=Shared::RefusalOwners(f);
    }
    out["operation"]=Shared::Inspect(f);out["attempts"]=watch.attempts;out["ordinary_refusals"]=refusals;out["bad_alloc_propagated"]=propagated;
    out["source_before_node"]=watch.semantic;out["record_node_requests"]=watch.nodes;
    Shared::Native::Require(watch.attempts<watch.sizes.size()&&watch.nodes<watch.origins.size(),"finite measured physical request sequence");
    Json origins=Json::array();for(size_t n=0;n<watch.nodes;++n)origins.push_back(static_cast<unsigned>(watch.origins[n]));out["cold_producer_kinds"]=origins;
    Json sizes=Json::array();for(size_t n=0;n<watch.attempts;++n)sizes.push_back(watch.sizes[n]);out["request_sizes"]=sizes;
    Shared::Native::Require(watch.semantic&&out["operation"]["complete"],"actual original physical positive/source");
    out["consumer"]=Shared::Finish(f);Shared::Native::Require(out["consumer"]["complete"],"actual current physical successor");
    out["physical_seconds"]=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
    Shared::Native::Require(out["physical_seconds"].get<double>()<=10.0,"original ten-second physical completion bound");
    const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
    Shared::Native::Require(caps.ProbeCompleted&&!caps.GlVersion.empty(),"actual queried GL driver");
    out["status"]=prefix<0?"PASS_MEASURED_ORIGINAL_PHYSICAL_POSITIVE_REFUSALS_NATIVE_AND_FULL51_OPEN":"PASS_ORIGINAL_PHYSICAL_REFUSAL_CURRENT_RECOVERY_FULL817_NATIVE_B05_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
inline Json RunLegacyReadinessControls()
{
  Json out={{"schema","b05-real-legacy-readiness-controls.v1"},{"status","FAIL"},{"cases",Json::array()},{"B05_complete",false}};
  try
  {
    Shared::Regime regime(true);Shared::Native::Deadline deadline;Shared::Fixture f;Shared::Configure(f,5);
    auto &w=f.physical.world;auto &mesh=w.GetMeshService();const auto coord=f.physical.coord;
    const auto started=std::chrono::steady_clock::now();
    const auto check=[&](const char *name,bool expected){
      auto state=Shared::Inspect(f);const bool actual=state["readiness"]["world_current"];
      out["cases"].push_back({{"name",name},{"expected_current",expected},{"actual_current",actual},{"state",state}});
      Shared::Native::Require(actual==expected,"actual legacy physical readiness control");
    };
    Shared::Operation(f);check("actual_current_baseline",true);
    w.GetBlockWorld().SetBlock({10,-40,8},8);
    Shared::Native::Settle(f.physical);
    mesh.MarkTerrainChunkMeshDirtySeamed({0,0,0},-48,-33,false,MeshRevisionBumpReason::PersistenceTerrainLoad);
    check("actual_unpublished_work",false);
    Shared::Operation(f);check("actual_work_rebuild",true);
    w.GetBlockWorld().SetBlock({9,-40,8},8);
    check("actual_voxel_edit_stales_calculation_and_mesh",false);
    Shared::Native::Settle(f.physical);
    Shared::Native::Require(w.HasCurrentChunkSliceLightSettlement(coord),"actual recalculation produces current settlement");
    check("actual_calculation_alone_does_not_publish_geometry",false);
    Shared::Operation(f);check("actual_voxel_rebuild",true);
    const auto *chunk=w.GetBlockWorld().GetChunkManager().GetChunk(coord);
    const auto block=chunk->GetBlockIdRevision(),light=chunk->GetLightFieldRevision();
    w.GetBlockWorld().SetBlock({16,-40,8},8);
    Shared::Native::Require(chunk->GetBlockIdRevision()==block&&chunk->GetLightFieldRevision()==light&&
        !w.GetBlockWorld().HasCompleteLightSamplingCalculation(coord,w.GetBlockRegistry().GetDefinitionsCatalogSnapshot()),
        "actual neighbor invalidates calculation certificate without changing target block/light revisions");
    check("actual_neighbor_stales_sampling_certificate",false);
    out["physical_seconds"]=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
    Shared::Native::Require(out["physical_seconds"].get<double>()<=10.0,"original ten-second physical completion bound");
    const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
    out["status"]="PASS_REAL_LEGACY_READY3_NOT_CURRENT4_CONTROLS_FULL_B05_OPEN";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
