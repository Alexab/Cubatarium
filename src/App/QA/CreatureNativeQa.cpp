#include "App/QA/CreatureNativeQa.h"

#include "Test/Native/CreatureQaCapture.h"
#include "Test/Native/CreatureQaWorldUserProbe.h"
#if !defined(__ANDROID__)
#include "App/Platform/DesktopPlatformWindow.h"
#include "Test/Native/HumanMotionQa.h"
#endif

namespace cutum::native_qa
{

void ExportCreatureQaFrames(UCore &core, UWorld &world,
                            std::shared_ptr<UShaderManager> shaders)
{
  cutum::ExportCreatureQaFrames(core, world, std::move(shaders));
}

void RunCreatureQaWorldUserProbe(UCore &core, UWorld &world)
{
  cutum::RunCreatureQaWorldUserProbe(core, world);
}

#if !defined(__ANDROID__)
void TickHumanMotionQa(UWorld &world, UCamera &camera,
                       UDesktopPlatformWindow &window, double time)
{
  cutum::TickHumanMotionQa(world, camera, window, time);
}
#endif

} // namespace cutum::native_qa
