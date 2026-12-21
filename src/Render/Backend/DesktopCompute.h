#pragma once

#include "Render/Backend/RenderBackendCaps.h"

namespace cutum
{

// The shipping desktop programs require #version 430 even when a 3.x
// context advertises both ARB_compute_shader and shader storage buffers.
constexpr bool SupportsDesktopCompute(int major, int minor)
{
  return major > 4 || (major == 4 && minor >= 3);
}

inline bool CanUseDesktopPacked(const RenderBackendCaps &caps)
{
  return caps.Platform == RenderPlatformKind::Desktop &&
         caps.HasCompute && caps.HasSsbo && !caps.ForceCpuBackends;
}

} // namespace cutum
