#ifndef OPAQUE_DEPTH_CAPTURE_H
#define OPAQUE_DEPTH_CAPTURE_H

#include "Render/GlIncludes.h"
#include "Render/Pipeline/RenderTextureUnits.h"

#include <glm/glm.hpp>
#include <memory>

namespace cutum
{

class UShaderProgram;

class UOpaqueDepthCapture
{
public:
  static constexpr GLenum kTextureUnit =
      RenderTextureUnitEnum(RenderTextureUnit::OpaqueDepth);

  void DestroyGpuResources();
  void CaptureFromDefaultFramebuffer(const glm::mat4 &projection);
  void Bind() const;
  void ApplyShaderUniforms(const std::shared_ptr<UShaderProgram> &shader,
                           bool enable) const;

  bool IsValid() const { return Texture != 0 && Width > 0 && Height > 0; }
  void InspectRenderImages(class RenderImageCensus &out) const;

private:
  void EnsureSize(int width, int height);

  glm::vec4 DepthProjection{0.0f};
  GLuint Texture{0};
  int Width{0};
  int Height{0};
};

} // namespace cutum

#endif
