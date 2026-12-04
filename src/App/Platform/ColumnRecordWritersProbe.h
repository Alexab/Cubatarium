#pragma once
#include "App/Core.h"
#include "Test/Native/ColumnRecordWriterCases.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace cutum
{
inline void RunColumnRecordWritersProbe(UCore &core,const UWorld &activeWorld)
{
  const char *path=std::getenv("CUBA_FLIGHT_QA_RECORD_WRITERS");if(!path||!*path)return;
  const auto root=std::filesystem::absolute(path).lexically_normal();
  if(std::filesystem::exists(root))throw std::runtime_error("B03 record writer probe requires a fresh output directory");
  std::filesystem::create_directories(root);
  const auto mode=activeWorld.GetLightingPipeline().GetMode();
  auto result=ColumnRecordNativeWriterProbe::NativeSettled(mode);
  result["application"]={{"requested_profile",core.GetRenderSettings().Lighting==LightingMode::Full?"full":"flat"},
                         {"active_pipeline",mode==LightingMode::Full?"full":"flat"}};
  std::ofstream out(root/"report.json");out<<result.dump(2)<<'\n';out.close();
  if(!out||result["status"]=="FAIL")throw std::runtime_error("B03 focused record writer probe failed;see its report");
}
}
