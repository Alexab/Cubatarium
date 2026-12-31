#pragma once
#include "Test/Native/ColumnRecordWriterCases.h"
#include "World/Streaming/WorldStreaming.h"
#include "World/Streaming/ColumnFlowExecutor.h"

namespace cutum
{
// Shared production operations only. The allocation observer belongs to the
// unit driver, never to the canonical application's native probe.
struct FocusRepairLifecycleCases
{
  using Native=ColumnRecordNativeWriterProbe;
  using Json=nlohmann::json;
  struct Fixture
  {
    Native::Enclosure physical;
    std::string kind;
    uint64_t declarations_before{};
    Json physical_setup;
    Json lifecycle_trace=Json::object();
  };
  static void CapturePredecessor(Fixture &f)
  {
    auto &p=f.physical;auto &cache=p.world.GetMeshService().GetCache();
    p.publication=cache.GetPublishCount(p.coord);p.published_light=cache.GetMeshPublishRevs(p.coord).light_rev;
    const auto *batches=cache.DebugGetChunkBatches(p.coord);
    Native::Require(batches&&!batches->empty()&&!batches->front().vertices.empty()&&!batches->front().indices.empty(),"actual focus predecessor storage");
    p.vertices=batches->front().vertices.data();p.indices=batches->front().indices.data();
    p.predecessor_digest=Native::EnclosureMeshDigest(p);
  }
  static void PrepareCold(Fixture &f)
  {
    auto &p=f.physical;auto &w=p.world;auto &mesh=w.GetMeshService();
    Native::Require(!w.GetColumnRecords().Find({0,0})&&!w.IsPendingLightBeforeMesh({0,0}),"actual cold focus has no upstream record/debt");
    CapturePredecessor(f);
    mesh.RemoveChunk({0,-2,0});
    Native::Require(w.GetBlockWorld().GetChunkManager().GetChunk({0,-2,0})&&!mesh.HasDrawableGreedyMesh({0,-2,0})&&!mesh.IsChunkMeshDirty(p.coord),"real sibling mesh retirement retains data and central predecessor");
    Native::OpenEnclosureRoof(p,false);
    const bool stale=mesh.ChunkHasStaleDarkFaces(p.coord,w.GetBlockWorld());
    Native::Require(p.mode==LightingMode::Full?stale:!stale,"actual profile-specific stale-dark witness");
    p.census=w.CountUnfinishedVisualNear({0,0,0},0);
    f.declarations_before=w.GetColumnRecords().ReadBirthSource().producer_declarations;
    f.physical_setup={{"unfinished_census",p.census},{"pending_light",w.IsPendingLightBeforeMesh({0,0})},{"upstream_record",w.GetColumnRecords().Find({0,0})!=nullptr},
      {"sibling_data_resident",w.GetBlockWorld().GetChunkManager().GetChunk({0,-2,0})!=nullptr},{"sibling_mesh_retired",!mesh.HasDrawableGreedyMesh({0,-2,0})},{"stale_dark",stale},
      {"declarations_before",f.declarations_before},{"published_light",p.published_light},{"current_light",p.current_light},
      {"baked_capture",mesh.GetCache().GetCaptureStore().LightInputsPolicy()==MeshLightInputs::Baked},
      {"private_field_binding",bool(mesh.GetCache().GetPublishedRenderLightBinding(p.coord))}};
    Native::Require(p.census>0&&!w.IsPendingLightBeforeMesh({0,0})&&!w.GetColumnRecords().Find({0,0}),"actual unfinished census without dominant pending record");
  }
  static int Operation(Fixture &f){return f.physical.world.AdmitUnfinishedVisualDemand(1);}
  static Json Inspect(Fixture &f,int admitted)
  {
    auto &p=f.physical;auto &w=p.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
    const auto &store=w.GetColumnRecords();const auto *record=store.Find({0,0});const auto source=store.ReadBirthSource();const auto &origin=source.producer.View();
    const auto *chunk=w.GetBlockWorld().GetChunkManager().GetChunk(p.coord);
    const auto *batches=cache.DebugGetChunkBatches(p.coord);
    const bool prior=batches&&!batches->empty()&&batches->front().vertices.data()==p.vertices&&batches->front().indices.data()==p.indices&&
      Native::EnclosureMeshDigest(p)==p.predecessor_digest&&cache.GetPublishCount(p.coord)==p.publication&&mesh.HasDrawableGreedyMesh(p.coord);
    const bool data=chunk&&chunk->GetLightFieldRevision()==p.current_light&&w.GetBlockWorld().GetBlock({8,-40,8})==8&&w.GetBlockWorld().GetBlock({8,-24,8})==0;
    const bool provenance=source.last_producer_valid&&source.Known()&&source.ProducerAttemptsUpper().has_value()&&
      origin.kind==ColumnRecordProducerKind::WorldFocusRepair&&origin.world==&w&&origin.owner==&mesh&&origin.input&&origin.position==p.coord&&
      chunk&&origin.incarnation==chunk->GetIncarnation()&&origin.epoch==cache.GetCaptureStore().WorldEpoch()&&origin.light_revision==p.current_light&&
      origin.frame==w.GetStreamingFrameEpoch()&&origin.input_revision==source.input_revision&&origin.source_revision+1==source.revision&&origin.items==1&&origin.protocol==p.current_light&&origin.min_y==-48&&origin.max_y==-33;
    const bool work=mesh.IsChunkMeshDirty(p.coord)||mesh.IsRemeshAfterApplyPending(p.coord)||mesh.HasInflightMeshBuild(p.coord)||mesh.IsPendingGpuApply(p.coord);
    const bool full=p.mode==LightingMode::Full;
    const bool complete=full?(record&&provenance&&record->visual_obligation==VisualObligation::LightRepair&&record->visual_attempt_id>0&&work&&source.producer_declarations>f.declarations_before):
      (!record&&source.producer_declarations==f.declarations_before&&source.ProducerAttemptsUpper().value_or(UINT64_MAX)==0);
    return {{"complete",complete&&data&&prior},{"data_preserved",data},{"predecessor_preserved",prior},{"admitted",admitted},
      {"record_present",record!=nullptr},{"actual_provenance",provenance},{"producer_kind",static_cast<unsigned>(origin.kind)},{"producer_protocol",origin.protocol},
      {"declarations",source.producer_declarations},{"declarations_before",f.declarations_before},{"executable_owner",work},
      {"visual_obligation",record?static_cast<unsigned>(record->visual_obligation):0},{"visual_attempt",record?record->visual_attempt_id:0},
      {"publication",cache.GetPublishCount(p.coord)},{"published_light",p.published_light},{"current_light",p.current_light}};
  }
  static Json Consume(Fixture &f)
  {
    auto &p=f.physical;auto &w=p.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
    mesh.RebuildChunkImmediate(w.GetBlockWorld(),w.GetBlockRegistry(),{0,-4,0});
    mesh.RebuildChunkImmediate(w.GetBlockWorld(),w.GetBlockRegistry(),{0,-2,0});
    mesh.RebuildChunkImmediate(w.GetBlockWorld(),w.GetBlockRegistry(),p.coord);
    bool current=true;for(int cy=-4;cy<=-2;++cy)current&=w.HasCurrentChunkSlicePublication({0,cy,0});
    const bool data=w.GetBlockWorld().GetBlock({8,-40,8})==8&&w.GetBlockWorld().GetBlock({8,-24,8})==0;
    return {{"complete",current&&data&&cache.GetPublishCount(p.coord)==p.publication+1},{"current_publication",current},
      {"data_preserved",data},{"publication",cache.GetPublishCount(p.coord)},{"published_light",cache.GetMeshPublishRevs(p.coord).light_rev},
      {"current_light",p.current_light}};
  }
  static Json RetireAndReload(Fixture &f)
  {
    auto &p=f.physical;auto &w=p.world;auto &mesh=w.GetMeshService();
    auto *streaming=const_cast<UWorldStreaming *>(w.GetStreamingService());Native::Require(streaming,"actual owned streaming service");
    const auto old_incarnation=w.GetBlockWorld().GetChunkManager().GetChunk(p.coord)->GetIncarnation();
    const auto prior_source=w.GetColumnRecords().ReadBirthSource();
    w.SetSpawnPoint({1608,-40,1608});const auto focus=UChunkManager::WorldToChunk(w.GetPreferredLoadFocusBlock());
    const int radius=streaming->GetColumnWorkRetentionRadius(w,focus);UColumnFlowExecutor retired_flow;
    const auto resident=streaming->ReadColumnRetentionOwnerSource(w,{0,0},focus,radius);
    const auto held=streaming->RetireUnownedColumnRecords(w,retired_flow,focus,radius,32);
    f.lifecycle_trace["resident"]={{"known",resident.Known()},{"owners",resident.owners},{"radius",radius},{"retired",held.retired},{"record",w.GetColumnRecords().Find({0,0})!=nullptr}};
    Native::Require(resident.Known()&&(resident.owners&2)&&held.retired==0&&bool(w.GetColumnRecords().Find({0,0}))==(p.mode==LightingMode::Full),"actual resident data retains its existing record");
    mesh.RemoveColumn({0,0,0},-4,-2);
    for(int cy=-4;cy<=-2;++cy)w.GetBlockWorld().GetChunkManager().RemoveChunk({0,cy,0});
    const auto empty=streaming->ReadColumnRetentionOwnerSource(w,{0,0},focus,radius);
    const auto retired=streaming->RetireUnownedColumnRecords(w,retired_flow,focus,radius,32);
    f.lifecycle_trace["empty"]={{"known",empty.Known()},{"owners",empty.owners},{"retired",retired.retired},{"record",w.GetColumnRecords().Find({0,0})!=nullptr}};
    Native::Require(empty.Known()&&empty.owners==0&&retired.retired==(p.mode==LightingMode::Full?1:0)&&!w.GetColumnRecords().Find({0,0}),"normal retirement removes the last unowned record");
    w.SetSpawnPoint({8,-40,8});
    const std::array<glm::ivec3,6> walls{{{-1,-3,0},{1,-3,0},{0,-4,0},{0,-2,0},{0,-3,-1},{0,-3,1}}};
    for(auto section:walls)for(int y=0;y<16;++y)for(int z=0;z<16;++z)for(int x=0;x<16;++x)w.GetBlockWorld().SetBlock(section*16+glm::ivec3(x,y,z),8);
    w.GetBlockWorld().SetBlock({8,-40,8},8);p.roof_open=false;Native::ComputeEnclosure(p);
    for(int cy=-4;cy<=-2;++cy)mesh.RebuildChunkImmediate(w.GetBlockWorld(),w.GetBlockRegistry(),{0,cy,0});
    const auto incarnation=w.GetBlockWorld().GetChunkManager().GetChunk(p.coord)->GetIncarnation();
    UChunkMeshCache::LitApplyMeshProbe probe{};mesh.FillLitApplyMeshProbe(p.coord,probe);
    Native::Require(incarnation!=old_incarnation&&probe.has_drawable&&(p.mode==LightingMode::Full?probe.fully_dark:!probe.fully_dark)&&!w.GetColumnRecords().Find({0,0}),"actual reload has new incarnation and real closed predecessor");
    PrepareCold(f);
    return {{"complete",true},{"resident_owner_mask",resident.owners},{"empty_owner_mask",empty.owners},{"retired_records",retired.retired},
      {"incarnation_changed",incarnation!=old_incarnation},{"old_incarnation",old_incarnation},{"new_incarnation",incarnation},
      {"prior_declarations",prior_source.producer_declarations},{"declarations_after_retirement",f.declarations_before}};
  }
  static void Configure(Fixture &f,const std::string &kind,LightingMode mode)
  {
    Native::Require(kind=="cold"||kind=="lifecycle","finite focus lifecycle case");f.kind=kind;
    Json base;Native::ConfigureEnclosure(f.physical,"relit-dark",mode,base);PrepareCold(f);
    Json life={{"complete",true},{"executed",false}};
    if(kind=="lifecycle")
    {
      const int admitted=Operation(f);Native::Require(Inspect(f,admitted)["complete"],"actual first-cycle focus repair");
      Native::Require(Consume(f)["complete"],"actual first-cycle current publication");life=RetireAndReload(f);life["executed"]=true;
    }
    f.physical_setup["lifecycle_executed"]=kind=="lifecycle";
    f.physical_setup["lifecycle_complete"]=life["complete"];
    f.physical_setup["incarnation_changed"]=life.value("incarnation_changed",false);
    f.physical_setup["retired_records"]=life.value("retired_records",size_t{0});
    f.physical_setup["resident_owner_mask"]=life.value("resident_owner_mask",0u);
    f.physical_setup["empty_owner_mask"]=life.value("empty_owner_mask",0u);
  }
};
}
