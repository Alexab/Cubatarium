#include "App/Platform/ColumnRecordWritersProbe.h"
#include "App/Core.h"
#include "Test/Native/ColumnRecordWriterCases.h"
#include "Test/Native/CoordinatorPhysicalWriterCases.h"
#include "Test/Native/CoordinatorPipelineWriterCases.h"
#include "Test/Native/CoordinatorCoverageWriterCases.h"
#include "Test/Native/FocusRepairLifecycleCases.h"
#include "Test/Native/RelitPlannerCases.h"
#include "Test/Native/RelitGpuRepairCases.h"
#include "Test/Native/RelitTrustedStickyCases.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace cutum
{
inline ColumnRecordNativeWriterProbe::Json ObserveTrustedStickyNativeState(RelitTrustedStickyCases::Fixture &fixture)
{
  using Native=ColumnRecordNativeWriterProbe;using Json=Native::Json;
  auto &w=fixture.physical.world;auto &mesh=w.GetMeshService();auto &cache=mesh.GetCache();
  auto &persistence=Native::Persistence(w);Json sections=Json::array();
  for(int cy=-4;cy<=-2;++cy)
  {
    const glm::ivec3 coord(0,cy,0);const auto *chunk=w.GetBlockWorld().GetChunkManager().GetChunk(coord);
    const auto *demand=w.GetRenderDemandStore().Find(coord);const auto published=cache.GetMeshPublishRevs(coord);
    Json row={{"coord",{0,cy,0}},{"chunk",chunk!=nullptr},{"incarnation",chunk?chunk->GetIncarnation():0},
      {"content",chunk?chunk->GetContentRevision():0},{"field",chunk?chunk->GetLightFieldRevision():0},
      {"registry_geom",mesh.GetChunkMeshRevision(coord)},{"publication",cache.GetPublishCount(coord)},
      {"published_geom",published.geom_rev},{"published_light",published.light_rev},
      {"inputs_current",cache.IsPublishedMeshCurrentForInputs(coord,w.GetBlockWorld())},
      {"current",w.HasCurrentChunkSlicePublication(coord)},{"settled",w.HasCurrentChunkSliceLightSettlement(coord)},
      {"satisfying",mesh.HasMeshSatisfyingColumnReady(coord)},{"dirty",mesh.IsChunkMeshDirty(coord)},
      {"preview",cache.HasProvisionalLightPreview(coord)},{"raa",mesh.IsRemeshAfterApplyPending(coord)},
      {"inflight",mesh.HasInflightMeshBuild(coord)},{"gpu_pending",mesh.IsPendingGpuApply(coord)},
      {"gpu_extract",mesh.IsGpuExtractInFlight(coord)},{"capture_pending",cache.HasPendingCaptureWork(coord)},
      {"demand_present",demand!=nullptr}};
    if(demand)row["demand"]={{"epoch",demand->world_epoch},{"incarnation",demand->incarnation},
      {"desired_geom",demand->desired_geom_rev},{"published_geom",demand->published_geom_rev},
      {"desired_light",demand->desired_light_rev},{"published_light",demand->published_light_rev},
      {"desired_coverage",demand->desired_coverage_gen},{"published_coverage",demand->published_coverage_gen}};
    sections.push_back(std::move(row));
  }
  return {{"world_address",reinterpret_cast<uintptr_t>(&w)},
    {"store_address",reinterpret_cast<uintptr_t>(&w.GetColumnRecords())},
    {"persistence_address",reinterpret_cast<uintptr_t>(&persistence)},
    {"world_epoch",cache.GetCaptureStore().WorldEpoch()},
    {"lighting_identity",w.GetBlockWorld().GetLightingConfigurationIdentity()},
    {"authority",kChunkDemandShadow()},{"disk_trusted",w.GetPhysicsTelemetry().DiskLightTrustedN},
    {"pending_disk_load",persistence.IsTerrainColumnDiskLoadPending({0,0,0})},
    {"io_quiescent",persistence.IsAsyncChunkIoQuiescent()},
    {"column_sticky",w.IsColumnStickyRemesh({0,0})},{"sections",std::move(sections)}};
}
inline ColumnRecordNativeWriterProbe::Json RunTrustedStickyColumnRecordWriterCase(
    const std::string &kind,LightingMode mode,const std::filesystem::path &root)
{
  using Native=ColumnRecordNativeWriterProbe;using Shared=RelitTrustedStickyCases;
  Native::Json out={{"schema","b03-actual-trusted-sticky-native-case.v1"},{"status","FAIL"},{"case",kind},
    {"profile",mode==LightingMode::Full?"full":"flat"},{"C04_complete",false},{"C03_complete",false},
    {"B03_complete",false},{"setup_trace",Native::Json::object()}};
  const auto started=std::chrono::steady_clock::now();
  try
  {
    Native::Require(kind=="trusted-sticky-standard"||kind=="trusted-sticky-consume","finite native trusted-load selector");
    const std::string path=kind.substr(std::string("trusted-sticky-").size());out["path"]=path;
    Native::Deadline deadline;Shared::Fixture fixture;
    const int trusted_before=fixture.physical.world.GetPhysicsTelemetry().DiskLightTrustedN;
    Shared::Configure(fixture,path,mode,root/"trusted-column",out["setup_trace"]);
    out["physical_setup"]=fixture.setup;out["incarnation_before_load"]=fixture.incarnation_before;
    out["incarnation_after_load"]=fixture.incarnation_after;
    const int trusted_after=fixture.physical.world.GetPhysicsTelemetry().DiskLightTrustedN;
    out["disk_trusted_before"]=trusted_before;out["disk_trusted_after"]=trusted_after;
    out["disk_trusted_delta"]=trusted_after-trusted_before;
    Native::Require(mode!=LightingMode::Full||(trusted_after==trusted_before+1&&fixture.sticky_before),
      "actual native Full trusted-load branch creates retained sticky work");
    out["native_before"]=ObserveTrustedStickyNativeState(fixture);
    Shared::Operation(fixture);out["admission"]=Shared::Inspect(fixture);
    out["native_after"]=ObserveTrustedStickyNativeState(fixture);
    Native::Require(out["admission"]["complete"],"actual native trusted-load notification retains data predecessor and owner");
    auto &store=fixture.physical.world.GetColumnRecords();const auto birth=store.ReadBirthSource();
    Shared::Operation(fixture);out["repeat"]=Shared::Inspect(fixture);
    out["repeat_birth_unchanged"]=store.ReadBirthSource().Same(birth);
    out["native_repeat"]=ObserveTrustedStickyNativeState(fixture);
    Native::Require(out["repeat"]["complete"]&&out["repeat_birth_unchanged"],"actual native trusted-load identical retry");
    Shared::Operation(fixture);out["equivalent_key"]=Shared::Inspect(fixture);
    out["equivalent_birth_unchanged"]=store.ReadBirthSource().Same(birth);
    out["native_equivalent"]=ObserveTrustedStickyNativeState(fixture);
    Native::Require(out["equivalent_key"]["complete"]&&out["equivalent_birth_unchanged"],"actual native trusted-load equivalent key");
    out["consumer"]=Shared::Consume(fixture);out["native_consumer"]=ObserveTrustedStickyNativeState(fixture);
    Native::Require(out["consumer"]["complete"],"actual native trusted-load current3 publication and real sticky retirement");
    const auto &caps=GetActiveRenderBackendCaps();const auto *glsl=glGetString(GL_SHADING_LANGUAGE_VERSION);
    out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted},
      {"glsl",glsl?reinterpret_cast<const char *>(glsl):""},{"force_cpu",caps.ForceCpuBackends},
      {"compute",caps.HasCompute},{"ssbo",caps.HasSsbo}};
    out["status"]="PASS_FOCUSED_TRUSTED_STICKY_REQUIRES_COMMITTED_C04";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  out["elapsed_ms"]=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
  if(out["elapsed_ms"].get<double>()>=10000){out["status"]="FAIL";out["exception"]="C04 native physical deadline";}
  return out;
}
inline ColumnRecordNativeWriterProbe::Json RunGpuRepairColumnRecordWriterCase(const std::string &kind,LightingMode mode)
{
  using Native=ColumnRecordNativeWriterProbe;using Shared=RelitGpuRepairCases;
  Native::Json out={{"schema","b03-actual-gpu-repair-native-case.v1"},{"status","FAIL"},{"case",kind},
    {"profile",mode==LightingMode::Full?"full":"flat"},{"G05_complete",false},{"C04_complete",false},
    {"C03_complete",false},{"B03_complete",false}};
  const auto started=Shared::Clock::now();
  try
  {
    Native::Require(kind.rfind("gpu-",0)==0,"explicit native GPU repair selector");
    const auto separator=kind.rfind('-');const auto operation=kind.substr(4,separator-4);const auto path=kind.substr(separator+1);
    Native::Deadline deadline;Shared::Fixture fixture;Shared::Configure(fixture,operation,path,mode);
    out["operation"]=operation;out["path"]=path;out["physical_setup"]=fixture.setup;out["before"]=fixture.before;
    Shared::Operation(fixture);out["admission"]=Shared::Inspect(fixture);Shared::RequirePositive(fixture,out["admission"]);
    auto &store=fixture.scene.physical.world.GetColumnRecords();const auto accepted=store.ReadBirthSource();
    Shared::Operation(fixture);out["repeat"]=Shared::Inspect(fixture);out["repeat_birth_unchanged"]=store.ReadBirthSource().Same(accepted);
    Native::Require(out["repeat"]["complete"].get<bool>()&&out["repeat_birth_unchanged"].get<bool>(),"actual native GPU repair repeat/source");
    Shared::Operation(fixture);out["equivalent_key"]=Shared::Inspect(fixture);out["equivalent_birth_unchanged"]=store.ReadBirthSource().Same(accepted);
    Native::Require(out["equivalent_key"]["complete"].get<bool>()&&out["equivalent_birth_unchanged"].get<bool>(),"actual native GPU repair equivalent/source");
    out["consumer"]=Shared::Consume(fixture);Native::Require(out["consumer"]["complete"].get<bool>(),"actual native current GPU or Flat consumer");
    out["gl"]=fixture.setup["gl"];out["status"]="PASS_FOCUSED_GPU_REPAIR_REQUIRES_COMMITTED_G05";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  out["elapsed_ms"]=std::chrono::duration<double,std::milli>(Shared::Clock::now()-started).count();
  if(out["elapsed_ms"].get<double>()>=10000){out["status"]="FAIL";out["exception"]="G05 native physical deadline";}
  return out;
}
inline ColumnRecordNativeWriterProbe::Json ObserveRelitPlannerNativeState(const RelitPlannerCases::Fixture &fixture)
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
inline ColumnRecordNativeWriterProbe::Json RunRelitPlannerColumnRecordWriterCase(const std::string &kind,LightingMode mode)
{
  using Native=ColumnRecordNativeWriterProbe;using Shared=RelitPlannerCases;
  Native::Json out={{"schema","b03-actual-relit-planner-native-case.v1"},{"status","FAIL"},{"case",kind},
    {"profile",mode==LightingMode::Full?"full":"flat"},{"G04_complete",false},{"C04_complete",false},{"C03_complete",false},{"B03_complete",false}};
  try
  {
    Native::Require(kind.rfind("planner-",0)==0,"explicit native planner selector");
    Native::Deadline deadline;Shared::Fixture fixture;Shared::Configure(fixture,kind.substr(8),mode);
    out["physical_setup"]=fixture.setup;out["native_before"]=ObserveRelitPlannerNativeState(fixture);
    Shared::Operation(fixture);out["admission"]=Shared::Inspect(fixture);out["native_after"]=ObserveRelitPlannerNativeState(fixture);
    Native::Require(out["admission"]["complete"],"actual native planner admission");
    const auto birth=fixture.physical.world.GetColumnRecords().ReadBirthSource();
    Shared::Operation(fixture);out["repeat"]=Shared::Inspect(fixture);
    out["repeat_birth_unchanged"]=fixture.physical.world.GetColumnRecords().ReadBirthSource().Same(birth);
    Native::Require(out["repeat"]["complete"]&&out["repeat_birth_unchanged"],"actual native hot planner projection");
    out["consumer"]=Shared::Consume(fixture);out["native_consumer"]=ObserveRelitPlannerNativeState(fixture);
    Native::Require(out["consumer"]["complete"],"actual native planner current successor and coverage");
    const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
    out["status"]="PASS_FOCUSED_RELIT_PLANNER_REQUIRES_COMMITTED_G04";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
inline ColumnRecordNativeWriterProbe::Json RunFocusLifecycleColumnRecordWriterCase(const std::string &kind,LightingMode mode)
{
  using Native=ColumnRecordNativeWriterProbe;using Shared=FocusRepairLifecycleCases;
  Native::Json out={{"schema","b03-actual-focus-lifecycle-native-case.v1"},{"status","FAIL"},{"case",kind},
    {"profile",mode==LightingMode::Full?"full":"flat"},{"G03_complete",false},{"C03_complete",false},{"B03_complete",false}};
  try
  {
    Native::Require(kind=="focus-cold"||kind=="focus-lifecycle","finite native focus lifecycle selector");
    Native::Deadline deadline;Shared::Fixture fixture;
    try{Shared::Configure(fixture,kind=="focus-cold"?"cold":"lifecycle",mode);}
    catch(...){out["physical_setup"]=fixture.physical_setup;out["lifecycle_trace"]=fixture.lifecycle_trace;throw;}
    out["physical_setup"]=fixture.physical_setup;out["lifecycle_trace"]=fixture.lifecycle_trace;
    out["admission"]=Shared::Inspect(fixture,Shared::Operation(fixture));
    Native::Require(out["admission"]["complete"],"actual native cold focus admission");
    const auto birth=fixture.physical.world.GetColumnRecords().ReadBirthSource();
    out["repeat"]=Shared::Inspect(fixture,Shared::Operation(fixture));
    out["repeat_birth_unchanged"]=fixture.physical.world.GetColumnRecords().ReadBirthSource().Same(birth);
    Native::Require(out["repeat"]["complete"]&&out["repeat_birth_unchanged"],"actual native equivalent focus projection");
    out["consumer"]=Shared::Consume(fixture);Native::Require(out["consumer"]["complete"],"actual native focus current successor");
    const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
    out["status"]="PASS_FOCUSED_COLD_LIFECYCLE_REQUIRES_COMMITTED_G03";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
inline ColumnRecordNativeWriterProbe::Json RunEnclosureColumnRecordWriterCase(const std::string &kind,LightingMode mode)
{
  using Native=ColumnRecordNativeWriterProbe;
  Native::Json out={{"schema","b03-actual-enclosure-native-case.v1"},{"status","FAIL"},{"case",kind},
    {"profile",mode==LightingMode::Full?"full":"flat"},{"G03_complete",false},{"G04_complete",false},
    {"C03_complete",false},{"B03_complete",false}};
  try
  {
    Native::Deadline deadline;Native::Enclosure fixture;
    Native::ConfigureEnclosure(fixture,kind,mode,out["physical_setup"]);
    const int result=Native::EnclosureOperation(fixture);out["admission"]=Native::InspectEnclosure(fixture,result);
    Native::Require(out["admission"]["complete"],"B03 actual native enclosure admission");
    const auto birth=fixture.world.GetColumnRecords().ReadBirthSource();
    const int repeated=Native::EnclosureOperation(fixture);out["repeat"]=Native::InspectEnclosure(fixture,repeated);
    out["repeat_birth_unchanged"]=fixture.world.GetColumnRecords().ReadBirthSource().Same(birth);
    Native::Require(out["repeat"]["complete"]&&out["repeat_birth_unchanged"],"B03 actual native enclosure equivalent-key projection");
    out["consumer"]=Native::FinishEnclosure(fixture);Native::Require(out["consumer"]["complete"],"B03 actual native enclosure successor");
    const auto &caps=GetActiveRenderBackendCaps();out["gl"]={{"version",caps.GlVersion},{"renderer",caps.GlRenderer},{"probed",caps.ProbeCompleted}};
    out["status"]="PASS_FOCUSED_ENCLOSURE_PHYSICAL_BRANCH_REQUIRES_FULL_G03_G04_MATRIX";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
void RunColumnRecordWritersProbe(UCore &core,const UWorld &activeWorld)
{
  const char *path=std::getenv("CUBA_FLIGHT_QA_RECORD_WRITERS");if(!path||!*path)return;
  const auto root=std::filesystem::absolute(path).lexically_normal();
  if(std::filesystem::exists(root))throw std::runtime_error("B03 record writer probe requires a fresh output directory");
  std::filesystem::create_directories(root);
  const auto mode=activeWorld.GetLightingPipeline().GetMode();
  const char *selected=std::getenv("CUBA_FLIGHT_QA_RECORD_WRITER_CASE");
  const std::string kind=selected&&*selected?selected:"settled";
  auto result=(kind.rfind("coordinator-O",0)==0&&std::stoi(kind.substr(13))>=39)?CoordinatorCoverageWriterProbe::RunNative(std::stoi(kind.substr(13))-1,mode):
    (kind=="coordinator-O37"||kind=="coordinator-O38")?CoordinatorPipelineWriterProbe::RunNative(std::stoi(kind.substr(13))-1,mode):
    kind.rfind("coordinator-O",0)==0?CoordinatorPhysicalWriterProbe::RunNative(std::stoi(kind.substr(13))-1):
    kind.rfind("trusted-sticky-",0)==0?RunTrustedStickyColumnRecordWriterCase(kind,mode,root):
    kind=="settled"?ColumnRecordNativeWriterProbe::NativeSettled(mode):
    (kind.rfind("gpu-",0)==0?RunGpuRepairColumnRecordWriterCase(kind,mode):
      (kind.rfind("planner-",0)==0?RunRelitPlannerColumnRecordWriterCase(kind,mode):
        (kind=="focus-cold"||kind=="focus-lifecycle"?RunFocusLifecycleColumnRecordWriterCase(kind,mode):RunEnclosureColumnRecordWriterCase(kind,mode))));
  result["application"]={{"requested_profile",core.GetRenderSettings().Lighting==LightingMode::Full?"full":"flat"},
                         {"active_pipeline",mode==LightingMode::Full?"full":"flat"}};
  std::ofstream out(root/"report.json");out<<result.dump(2)<<'\n';out.close();
  if(!out||result["status"]=="FAIL")throw std::runtime_error("B03 focused record writer probe failed;see its report");
}
}
