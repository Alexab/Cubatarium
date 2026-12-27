#pragma once

#include "Render/Backend/RenderBackendCaps.h"
#include "World/Lighting/IULightingSeedBackend.h"

#include <memory>

namespace cutum
{

class UWorld;

/// Select commit-time lighting seed backend from capability caps (E4).
/// PreferGpuLightingSeed lives in RenderBackendCaps.h.
std::unique_ptr<IULightingSeedBackend>
SelectLightingSeedBackend(UWorld &world, int relight_min, int relight_max,
                          const RenderBackendCaps &caps);

} // namespace cutum
