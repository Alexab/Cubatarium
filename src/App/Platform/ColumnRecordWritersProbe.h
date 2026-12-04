#pragma once
#include "App/Core.h"
#include "Test/Native/ColumnRecordWriterCases.h"
#include "Test/Native/FocusRepairLifecycleCases.h"
#include "Test/Native/RelitPlannerCases.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace cutum
{
inline ColumnRecordNativeWriterProbe::Json RunRelitPlannerColumnRecordWriterCase(const std::string &kind,LightingMode mode)
{
  using Native=ColumnRecordNativeWriterProbe;using Shared=RelitPlannerCases;
  Native::Json out={{"schema","b03-actual-relit-planner-native-case.v1"},{"status","FAIL"},{"case",kind},
    {"profile",mode==LightingMode::Full?"full":"flat"},{"G04_complete",false},{"C04_complete",false},{"C03_complete",false},{"B03_complete",false}};
  try
  {
    Native::Require(kind.rfind("planner-",0)==0,"explicit native planner selector");
    Native::Deadline deadline;Shared::Fixture fixture;Shared::Configure(fixture,kind.substr(8),mode);
    out["physical_setup"]=fixture.setup;Shared::Operation(fixture);out["admission"]=Shared::Inspect(fixture);
    Native::Require(out["admission"]["complete"],"actual native planner admission");
    const auto birth=fixture.physical.world.GetColumnRecords().ReadBirthSource();
    Shared::Operation(fixture);out["repeat"]=Shared::Inspect(fixture);
    out["repeat_birth_unchanged"]=fixture.physical.world.GetColumnRecords().ReadBirthSource().Same(birth);
    Native::Require(out["repeat"]["complete"]&&out["repeat_birth_unchanged"],"actual native hot planner projection");
    out["consumer"]=Shared::Consume(fixture);Native::Require(out["consumer"]["complete"],"actual native planner current successor and coverage");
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
inline void RunColumnRecordWritersProbe(UCore &core,const UWorld &activeWorld)
{
  const char *path=std::getenv("CUBA_FLIGHT_QA_RECORD_WRITERS");if(!path||!*path)return;
  const auto root=std::filesystem::absolute(path).lexically_normal();
  if(std::filesystem::exists(root))throw std::runtime_error("B03 record writer probe requires a fresh output directory");
  std::filesystem::create_directories(root);
  const auto mode=activeWorld.GetLightingPipeline().GetMode();
  const char *selected=std::getenv("CUBA_FLIGHT_QA_RECORD_WRITER_CASE");
  const std::string kind=selected&&*selected?selected:"settled";
  auto result=kind=="settled"?ColumnRecordNativeWriterProbe::NativeSettled(mode):
    (kind.rfind("planner-",0)==0?RunRelitPlannerColumnRecordWriterCase(kind,mode):
      (kind=="focus-cold"||kind=="focus-lifecycle"?RunFocusLifecycleColumnRecordWriterCase(kind,mode):RunEnclosureColumnRecordWriterCase(kind,mode)));
  result["application"]={{"requested_profile",core.GetRenderSettings().Lighting==LightingMode::Full?"full":"flat"},
                         {"active_pipeline",mode==LightingMode::Full?"full":"flat"}};
  std::ofstream out(root/"report.json");out<<result.dump(2)<<'\n';out.close();
  if(!out||result["status"]=="FAIL")throw std::runtime_error("B03 focused record writer probe failed;see its report");
}
}
