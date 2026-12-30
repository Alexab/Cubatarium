#pragma once

#include <memory>

namespace cutum
{

class IUWorldRenderReadModel;
class USelectionOutlinePass;
class UShaderProgram;

class UBiomeDebugOverlayPass
{
public:
  static void Render(const IUWorldRenderReadModel &world,
                     const std::shared_ptr<UShaderProgram> &outlineShader,
                     USelectionOutlinePass &outlinePass);
};

} // namespace cutum
