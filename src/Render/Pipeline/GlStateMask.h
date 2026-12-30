#ifndef GL_STATE_MASK_H
#define GL_STATE_MASK_H

#include <cstdint>

namespace cutum
{

enum class GlStateBit : uint32_t
{
  DepthTest = 1u << 0,
  DepthFunc = 1u << 1,
  DepthMask = 1u << 2,
  Blend = 1u << 3,
  CullFace = 1u << 4,
  StencilTest = 1u << 5,
  StencilOps = 1u << 6,
  ColorMask = 1u << 7,
  ViewportFb = 1u << 8,
  BlendFunc = 1u << 9,
  LineWidth = 1u << 10,
  PolygonOffset = 1u << 11,
};

using GlStateMask = uint32_t;

inline constexpr GlStateMask operator|(GlStateBit a, GlStateBit b)
{
  return static_cast<GlStateMask>(a) | static_cast<GlStateMask>(b);
}

inline constexpr GlStateMask operator|(GlStateMask a, GlStateBit b)
{
  return a | static_cast<GlStateMask>(b);
}

/// FBO icon Render (UObjectIconCache).
inline constexpr GlStateMask kGlMaskIconFbo =
    GlStateBit::ViewportFb | GlStateBit::DepthTest | GlStateBit::Blend |
    GlStateBit::CullFace;

/// Greedy Transparent multi-pass (depth/stencil/color mask only).
inline constexpr GlStateMask kGlMaskTransparentPipeline =
    GlStateBit::DepthFunc | GlStateBit::DepthMask | GlStateBit::StencilTest |
    GlStateBit::StencilOps | GlStateBit::ColorMask;

/// Saves depth test + blend for 2D HUD/help/text overlay passes.
inline constexpr GlStateMask kGlMaskOverlay2D =
    GlStateBit::DepthTest | GlStateBit::Blend;

/// Saves depth/blend/cull around world cube draw setup.
inline constexpr GlStateMask kGlMaskDrawCubeRestore =
    GlStateBit::DepthTest | GlStateBit::Blend | GlStateBit::CullFace;

/// First-person viewmodel pass (default FB, clear depth, own projection).
inline constexpr GlStateMask kGlMaskFpViewmodel3D =
    GlStateBit::ViewportFb | GlStateBit::DepthTest | GlStateBit::DepthFunc |
    GlStateBit::DepthMask | GlStateBit::Blend | GlStateBit::CullFace;

} // namespace cutum

#endif
