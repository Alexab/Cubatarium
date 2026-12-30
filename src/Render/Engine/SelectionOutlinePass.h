#pragma once

#include "Gpu/GlIncludes.h"
#include <glm/glm.hpp>
#include <memory>

namespace cutum
{

class IUWorldRenderReadModel;
class UBlockCrackOverlayPass;
class UShaderProgram;
class TerrainGpuBufferCensus;

class USelectionOutlinePass
{
public:
  bool InitOutlineBuffers();
  void DestroyOutlineBuffers();
  bool InitOutlineHaloBuffers();
  void DestroyOutlineHaloBuffers();
  void DestroyGpuResources();

  void InspectGpuBuffers(TerrainGpuBufferCensus &out) const;

  void DrawBoxWireframe(const std::shared_ptr<UShaderProgram> &outlineShader,
                        const glm::mat4 &mvp, const glm::vec4 &color);
  void DrawOutlineHalo(const std::shared_ptr<UShaderProgram> &outlineShader,
                       const glm::mat4 &viewProj, const glm::ivec3 &cell,
                       float widthPx, const glm::vec4 &color);
  void RenderSelectionOutline(
      const std::shared_ptr<UShaderProgram> &outlineShader,
      const IUWorldRenderReadModel &world, float overlayUiScale);
  void RenderBlockCrackOverlay(
      const std::shared_ptr<UShaderProgram> &outlineShader,
      const IUWorldRenderReadModel &world,
      UBlockCrackOverlayPass &blockCrackPass);

private:
  GLuint outlineVAO{0};
  GLuint outlineVBO{0};
  GLuint outlineEBO{0};
  GLuint outlineHaloVAO{0};
  GLuint outlineHaloVBO{0};
  GLuint outlineHaloEBO{0};
};

} // namespace cutum
