#include "World/Lighting/LightingPipelineFactory.h"
#include "Render/Backend/ForceCpuBackends.h"
#include "World/Lighting/FlatLightingPipeline.h"
#include "World/Lighting/FullLightingPipeline.h"
#include "World/Lighting/GpuFullLightingPipeline.h"

namespace cutum
{

std::unique_ptr<IULightingPipeline>
ULightingPipelineFactory::Create(LightingMode mode)
{
  if (mode == LightingMode::Flat)
  {
    return std::make_unique<UFlatLightingPipeline>();
  }
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  if (!ForceCpuBackendsRequested())
    return std::make_unique<UGpuFullLightingPipeline>();
#endif
  return std::make_unique<UFullLightingPipeline>();
}

} // namespace cutum
