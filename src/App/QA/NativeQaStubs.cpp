#include "App/Application.h"
#include "App/Platform/CatalogRuntimeDomainProbe.h"
#include "Core/Platform/Log.h"
#include "App/QA/ApplicationNativeQa.h"
#include "App/QA/CreatureNativeQa.h"
#include "Render/Items/FpViewmodelRenderer.h"
#include "Render/Engine/GeometryEngine.h"
#include "World/Core/World.h"
#include <nlohmann/json.hpp>

#if !defined(__ANDROID__)
#include "App/Platform/ColumnRecordWritersProbe.h"
#include "App/Platform/SaveErrorUiProbe.h"
#include "App/Platform/StreamingSchedulerReinitProbe.h"
#include "App/Platform/TerrainSaveFailureProbe.h"
#include "App/QA/WindowManagerNativeQa.h"
#include "App/QA/ResourcePackSmoke.h"
#endif

namespace cutum
{

namespace native_qa
{

void BeginFpPerfTiming() {}
void EndFpPerfTiming() {}
void RecordWorldCarryAudit(UWorld &) {}

void DrawFpViewmodelWithAudit(UFpViewmodelRenderer &renderer,
                              FpViewmodelDrawParams &params)
{
  renderer.DrawWorldOverlay(params);
}

void PaintWorldWithAudits(UGeometryEngine &geometry, UWorld &world,
                          int width, int height, double viewDuration)
{
  geometry.Paint(width, height, viewDuration);
  world.RecordFirstRenderedRequiredRing();
}

bool CaptureWorldVisualQa(UWorld &, UApplication &, int, int)
{
  return false;
}

void ExportCreatureQaFrames(UCore &, UWorld &, std::shared_ptr<UShaderManager>)
{
}

void RunCreatureQaWorldUserProbe(UCore &, UWorld &) {}

#if !defined(__ANDROID__)
void TickHumanMotionQa(UWorld &, UCamera &, UDesktopPlatformWindow &, double) {}

struct UWindowManagerNativeQaSession::Impl
{
};

UWindowManagerNativeQaSession::UWindowManagerNativeQaSession(
    UWorld *, const ItemSurfaceFieldObservation *)
{
}

UWindowManagerNativeQaSession::~UWindowManagerNativeQaSession() = default;

LightPublicationObservation *
UWindowManagerNativeQaSession::GetLightPublicationObserver() noexcept
{
  return nullptr;
}

void UWindowManagerNativeQaSession::BeginFrame(UWorld *, uint64_t) {}

void UWindowManagerNativeQaSession::PrepareRender(
    GLFWwindow *, UWorld &, ItemSurfaceFieldObservation &,
    std::optional<unsigned>, unsigned, uint64_t)
{
}

void UWindowManagerNativeQaSession::AfterRender() {}
void UWindowManagerNativeQaSession::FinishFrame(UWorld *, uint64_t) {}
void UWindowManagerNativeQaSession::DisarmFrame() {}
void UWindowManagerNativeQaSession::Finalize() {}
#endif

} // namespace native_qa

void UApplication::RunOwnershipUiQa(const std::string &) {}
void UApplication::RunPlayerWindowQa(const std::string &) {}
void UApplication::RunItemLabQa(const std::string &) {}
void UApplication::RunInventoryIconsQa(const std::string &) {}
void UApplication::UpdateNativeItemsQa(double) {}
void UApplication::RecordItemPerformanceFrame(double, double) {}

void InspectWorldPackedBuffers(const UWorld &, TerrainGpuBufferCensus &) {}

nlohmann::json DescribeNativeThreadStacks()
{
  return nlohmann::json::object();
}

void WriteCatalogRuntimeDomain(const UCore &, const UApplication &,
                               CatalogLauncherRootsView, const char *,
                               const char *)
{
}

#if !defined(__ANDROID__)
struct FastGenerationExitProbe
{
};

nlohmann::json
RunStreamingSchedulerReinitProbe(const std::filesystem::path &)
{
  return nlohmann::json::object();
}

void RunStreamingGenerationShutdownProbe(UCore &) {}

std::shared_ptr<FastGenerationExitProbe>
ArmFastGenerationExitProbe(const char *, const std::shared_ptr<UWorld> &,
                           const std::string &, const std::string &, int, int)
{
  return {};
}

FastGenerationExitObservation *
ObserveFastGenerationExit(FastGenerationExitProbe *) noexcept
{
  return nullptr;
}

int RecordFastGenerationExit(FastGenerationExitProbe &, int exit_code)
{
  return exit_code;
}

void RecordFastGenerationExitFailure(FastGenerationExitProbe &,
                                     const char *) noexcept
{
}

void RunColumnRecordWritersProbe(UCore &, const UWorld &) {}

void RunSaveErrorUiProbe(UApplication &, UCore &, UDesktopPlatformWindow &) {}

void RunTerrainSaveFailureProbe(UCore &) {}

int RunResourcePackSmoke(IUPlatformPaths &)
{
  CubatariumLogError("ResourcePacks",
                     "Resource pack smoke is disabled "
                     "(CUBATARIUM_ENABLE_NATIVE_QA=OFF)");
  return 1;
}
#endif

} // namespace cutum
