#ifndef GUI_RENDERER_H
#define GUI_RENDERER_H

#include "Gui/Batch/UiQuadBatch.h"
#include "Gui/Batch/UiTexturedQuadBatch.h"
#include "Gui/Core/GuiTypes.h"
#include "Gui/Interfaces/IUGuiRenderer.h"
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <vector>

namespace cutum
{

class UTextRenderer;
class UShaderManager;

class UGuiRenderer : public IUGuiRenderer
{
public:
  UGuiRenderer();
  ~UGuiRenderer() override;

  bool Initialize(std::shared_ptr<UShaderManager> shaderManager,
                  std::shared_ptr<UTextRenderer> textRenderer);
  void Shutdown();
  void InspectGpuBuffers(class TerrainGpuBufferCensus &out) const;

  void BeginFrame(int window_width, int window_height) override;
  void EndFrame() override;

  void DrawFilledRect(const GuiRect &rect, const glm::vec4 &color) override;
  void DrawBorderRect(const GuiRect &rect, const glm::vec4 &color,
                      int thicknessPx) override;
  void DrawTexturedRect(const GuiRect &rect, GLuint texture,
                        const glm::vec4 &tint = glm::vec4(1.0f)) override;
  /// @p yTop — отступ сверху (как в GUI), не baseline FreeType.
  void DrawText(const std::string &text, int x, int yTop,
                const glm::vec3 &color) override;
  void DrawTextAlpha(const std::string &text, int x, int yTop,
                     const glm::vec4 &color) override;
  void DrawTextCenteredInRect(const GuiRect &rect, const std::string &text,
                              const glm::vec3 &color) override;
  int MeasureTextWidth(const std::string &text) const override;
  int MeasureTextHeight(const std::string &text = "Ag") const override;

  void PushClipRect(const GuiRect &rect) override;
  void PopClipRect() override;

  int GetWindowWidth() const override { return WindowWidth; }
  int GetWindowHeight() const override { return WindowHeight; }

  void SetTextScale(float scale) override { TextScale = scale; }
  float GetTextScale() const override { return TextScale; }

private:
  friend class UGuiContext;
  void ApplyClipStack();

  std::shared_ptr<UTextRenderer> TextRenderer;
  UGuiQuadBatch QuadBatch;
  UGuiTexturedQuadBatch TexturedQuadBatch;
  int WindowWidth{0};
  int WindowHeight{0};
  float TextScale{1.f};
  std::vector<GuiRect> ClipStack;
};

} // namespace cutum

#endif
