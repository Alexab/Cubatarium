#ifndef GL_STATE_SCOPE_H
#define GL_STATE_SCOPE_H

#include "Render/Pipeline/GlStateMask.h"

#include "Gpu/GlIncludes.h"

namespace cutum
{

/// Sets glLineWidth clamped to GL_ALIASED_LINE_WIDTH_RANGE so OpenGL Core
/// Profile contexts (whose max aliased line width is 1.0) never raise
/// GL_INVALID_VALUE.
void SetClampedGlLineWidth(float width);

/// Saves selected OpenGL state on construction and restores it on destruction.
class UGlStateScope
{
public:
  explicit UGlStateScope(GlStateMask mask);
  ~UGlStateScope();

  UGlStateScope(const UGlStateScope &) = delete;
  UGlStateScope &operator=(const UGlStateScope &) = delete;

private:
  GlStateMask Mask{0};

  GLboolean DepthTest{GL_FALSE};
  GLint DepthFunc{0};
  GLboolean DepthMask{GL_TRUE};
  GLboolean Blend{GL_FALSE};
  GLboolean CullFace{GL_FALSE};
  GLboolean StencilTest{GL_FALSE};
  GLint StencilFunc{GL_ALWAYS};
  GLint StencilRef{0};
  GLint StencilValueMask{0xFF};
  GLint StencilWriteMask{0xFF};
  GLint StencilFail{GL_KEEP};
  GLint StencilZFail{GL_KEEP};
  GLint StencilZPass{GL_KEEP};
  GLboolean ColorMask[4]{GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};

  GLint Framebuffer{0};
  GLint ReadFramebuffer{0};
  GLint Viewport[4]{0, 0, 0, 0};
  GLint ActiveTexture{0};
  GLint BoundTexture{0};
  GLint Program{0};
  GLint Vao{0};
  GLint BlendSrcRgb{GL_SRC_ALPHA};
  GLint BlendDstRgb{GL_ONE_MINUS_SRC_ALPHA};
  GLint BlendSrcAlpha{GL_ONE};
  GLint BlendDstAlpha{GL_ONE_MINUS_SRC_ALPHA};
  GLfloat LineWidth{1.0f};
  GLboolean PolygonOffsetFill{GL_FALSE};
  GLfloat PolygonOffsetFactor{0.0f};
  GLfloat PolygonOffsetUnits{0.0f};
};

} // namespace cutum

#endif
