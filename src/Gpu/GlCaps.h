#pragma once

#include "Gpu/RenderBackendCaps.h"

namespace cutum
{

/// Centralized compile-time and runtime OpenGL / OpenGL ES capability queries.
/// Keeps platform capability checks out of ad-hoc #ifdef chains where runtime
/// branching is valid (header/symbol availability guards remain compile-time).
struct GlCaps
{
  static constexpr bool IsGlesBuild() noexcept
  {
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
    return true;
#else
    return false;
#endif
  }

  static constexpr bool SupportsUnpackSwapBytes() noexcept
  {
    return !IsGlesBuild();
  }

  static constexpr bool SupportsGlTimerQueries() noexcept
  {
    return !IsGlesBuild();
  }

  static bool SupportsDesktopCompute(const RenderBackendCaps &caps) noexcept
  {
    return !IsGlesBuild() && !caps.ForceCpuBackends && caps.HasCompute &&
           caps.HasSsbo && caps.Platform == RenderPlatformKind::Desktop;
  }

  static bool SupportsDesktopMdi(const RenderBackendCaps &caps) noexcept
  {
    return !IsGlesBuild() && !caps.ForceCpuBackends &&
           caps.HasMultiDrawIndirect &&
           caps.Platform == RenderPlatformKind::Desktop;
  }

  static bool SupportsDesktopCompute() noexcept
  {
    return SupportsDesktopCompute(GetActiveRenderBackendCaps());
  }

  static bool SupportsDesktopMdi() noexcept
  {
    return SupportsDesktopMdi(GetActiveRenderBackendCaps());
  }
};

} // namespace cutum
