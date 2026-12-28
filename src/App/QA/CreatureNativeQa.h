#ifndef CREATURE_NATIVE_QA_H
#define CREATURE_NATIVE_QA_H

#include <memory>

namespace cutum
{

class UCamera;
class UCore;
class UDesktopPlatformWindow;
class UShaderManager;
class UWorld;

namespace native_qa
{

void ExportCreatureQaFrames(UCore &core, UWorld &world,
                            std::shared_ptr<UShaderManager> shaders);
void RunCreatureQaWorldUserProbe(UCore &core, UWorld &world);
#if !defined(__ANDROID__)
void TickHumanMotionQa(UWorld &world, UCamera &camera,
                       UDesktopPlatformWindow &window, double time);
#endif

} // namespace native_qa
} // namespace cutum

#endif
