#include "Core/Settings/RenderSettings.h"
#include "Core/Settings/GraphicsQualityProfile.h"

namespace cutum
{

RenderSettings RenderSettings::FromPreset(PerformancePreset preset)
{
  return GraphicsQualityProfile::FromPreset(preset).MakeRenderSettings();
}

} // namespace cutum
