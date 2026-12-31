#include "Render/Pipeline/GlStateScope.h"

#include "Gpu/GlIncludes.h"
#include <algorithm>
#include <cmath>

namespace cutum
{

void SetClampedGlLineWidth(float width)
{
  GLfloat range[2] = {1.0f, 1.0f};
  glGetFloatv(GL_ALIASED_LINE_WIDTH_RANGE, range);
  const float minW = (std::isfinite(range[0]) && range[0] > 0.0f) ? range[0] : 1.0f;
  const float maxW = (std::isfinite(range[1]) && range[1] >= minW) ? range[1] : minW;
  const float clamped =
      std::isfinite(width) ? std::clamp(width, minW, maxW) : minW;
  glLineWidth(clamped);
}

namespace
{

bool HasBit(GlStateMask mask, GlStateBit bit)
{
  return (mask & static_cast<GlStateMask>(bit)) != 0;
}

} // namespace

UGlStateScope::UGlStateScope(GlStateMask mask) : Mask(mask)
{
  if (HasBit(Mask, GlStateBit::ViewportFb))
  {
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &Framebuffer);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &ReadFramebuffer);
    glGetIntegerv(GL_VIEWPORT, Viewport);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &ActiveTexture);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &BoundTexture);
    glGetIntegerv(GL_CURRENT_PROGRAM, &Program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &Vao);
  }
  if (HasBit(Mask, GlStateBit::DepthTest))
  {
    glGetBooleanv(GL_DEPTH_TEST, &DepthTest);
  }
  if (HasBit(Mask, GlStateBit::DepthFunc))
  {
    glGetIntegerv(GL_DEPTH_FUNC, &DepthFunc);
  }
  if (HasBit(Mask, GlStateBit::DepthMask))
  {
    glGetBooleanv(GL_DEPTH_WRITEMASK, &DepthMask);
  }
  if (HasBit(Mask, GlStateBit::Blend))
  {
    glGetBooleanv(GL_BLEND, &Blend);
  }
  if (HasBit(Mask, GlStateBit::CullFace))
  {
    glGetBooleanv(GL_CULL_FACE, &CullFace);
  }
  if (HasBit(Mask, GlStateBit::StencilTest))
  {
    glGetBooleanv(GL_STENCIL_TEST, &StencilTest);
  }
  if (HasBit(Mask, GlStateBit::StencilOps))
  {
    glGetIntegerv(GL_STENCIL_FUNC, &StencilFunc);
    glGetIntegerv(GL_STENCIL_REF, &StencilRef);
    glGetIntegerv(GL_STENCIL_VALUE_MASK, &StencilValueMask);
    glGetIntegerv(GL_STENCIL_WRITEMASK, &StencilWriteMask);
    glGetIntegerv(GL_STENCIL_FAIL, &StencilFail);
    glGetIntegerv(GL_STENCIL_PASS_DEPTH_FAIL, &StencilZFail);
    glGetIntegerv(GL_STENCIL_PASS_DEPTH_PASS, &StencilZPass);
  }
  if (HasBit(Mask, GlStateBit::ColorMask))
  {
    glGetBooleanv(GL_COLOR_WRITEMASK, ColorMask);
  }
  if (HasBit(Mask, GlStateBit::BlendFunc))
  {
    glGetIntegerv(GL_BLEND_SRC_RGB, &BlendSrcRgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &BlendDstRgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &BlendSrcAlpha);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &BlendDstAlpha);
  }
  if (HasBit(Mask, GlStateBit::LineWidth))
  {
    glGetFloatv(GL_LINE_WIDTH, &LineWidth);
  }
  if (HasBit(Mask, GlStateBit::PolygonOffset))
  {
    PolygonOffsetFill = glIsEnabled(GL_POLYGON_OFFSET_FILL);
    glGetFloatv(GL_POLYGON_OFFSET_FACTOR, &PolygonOffsetFactor);
    glGetFloatv(GL_POLYGON_OFFSET_UNITS, &PolygonOffsetUnits);
  }
}

UGlStateScope::~UGlStateScope()
{
  if (HasBit(Mask, GlStateBit::ColorMask))
  {
    glColorMask(ColorMask[0], ColorMask[1], ColorMask[2], ColorMask[3]);
  }
  if (HasBit(Mask, GlStateBit::StencilOps))
  {
    glStencilFunc(StencilFunc, StencilRef, StencilValueMask);
    glStencilOp(StencilFail, StencilZFail, StencilZPass);
    glStencilMask(StencilWriteMask);
  }
  if (HasBit(Mask, GlStateBit::StencilTest))
  {
    if (StencilTest)
    {
      glEnable(GL_STENCIL_TEST);
    }
    else
    {
      glDisable(GL_STENCIL_TEST);
    }
  }
  if (HasBit(Mask, GlStateBit::DepthMask))
  {
    glDepthMask(DepthMask);
  }
  if (HasBit(Mask, GlStateBit::DepthFunc))
  {
    glDepthFunc(static_cast<GLenum>(DepthFunc));
  }
  if (HasBit(Mask, GlStateBit::DepthTest))
  {
    if (DepthTest)
    {
      glEnable(GL_DEPTH_TEST);
    }
    else
    {
      glDisable(GL_DEPTH_TEST);
    }
  }
  if (HasBit(Mask, GlStateBit::CullFace))
  {
    if (CullFace)
    {
      glEnable(GL_CULL_FACE);
    }
    else
    {
      glDisable(GL_CULL_FACE);
    }
  }
  if (HasBit(Mask, GlStateBit::PolygonOffset))
  {
    glPolygonOffset(PolygonOffsetFactor, PolygonOffsetUnits);
    if (PolygonOffsetFill)
    {
      glEnable(GL_POLYGON_OFFSET_FILL);
    }
    else
    {
      glDisable(GL_POLYGON_OFFSET_FILL);
    }
  }
  if (HasBit(Mask, GlStateBit::LineWidth))
  {
    SetClampedGlLineWidth(LineWidth);
  }
  if (HasBit(Mask, GlStateBit::BlendFunc))
  {
    glBlendFuncSeparate(BlendSrcRgb, BlendDstRgb, BlendSrcAlpha, BlendDstAlpha);
  }
  if (HasBit(Mask, GlStateBit::Blend))
  {
    if (Blend)
    {
      glEnable(GL_BLEND);
    }
    else
    {
      glDisable(GL_BLEND);
    }
  }
  if (HasBit(Mask, GlStateBit::ViewportFb))
  {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(Framebuffer));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(ReadFramebuffer));
    glViewport(Viewport[0], Viewport[1], Viewport[2], Viewport[3]);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(BoundTexture));
    glActiveTexture(static_cast<GLenum>(ActiveTexture));
    glUseProgram(static_cast<GLuint>(Program));
    glBindVertexArray(static_cast<GLuint>(Vao));
  }
}

} // namespace cutum
