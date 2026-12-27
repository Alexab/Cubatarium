#include "World/Lighting/LightingSeedBackendFactory.h"
#include "World/Lighting/CpuLightingSeedBackend.h"

namespace cutum
{

std::unique_ptr<IULightingSeedBackend>
SelectLightingSeedBackend(UWorld &world, int relight_min, int relight_max,
                          const RenderBackendCaps &caps)
{
  return std::make_unique<UCpuLightingSeedBackend>(
      world, relight_min, relight_max, PreferGpuLightingSeed(caps));
}

} // namespace cutum
