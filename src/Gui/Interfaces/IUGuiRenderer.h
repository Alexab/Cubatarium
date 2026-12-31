#ifndef IU_GUI_RENDERER_H
#define IU_GUI_RENDERER_H

#include "Gui/Core/GuiTypes.h"
#include <glm/glm.hpp>
#include <string>

typedef unsigned int GLuint;

namespace cutum
{

class IUGuiRenderer
{
public:
  virtual ~IUGuiRenderer() = default;

  virtual void BeginFrame(int windowWidth, int windowHeight) = 0;
  virtual void EndFrame() = 0;

  virtual void DrawFilledRect(const GuiRect &rect, const glm::vec4 &color) = 0;
  virtual void DrawBorderRect(const GuiRect &rect, const glm::vec4 &color,
                              int thicknessPx) = 0;
  virtual void DrawTexturedRect(const GuiRect &rect, GLuint texture,
                                const glm::vec4 &tint = glm::vec4(1.0f)) = 0;
  virtual void DrawText(const std::string &text, int x, int yTop,
                        const glm::vec3 &color) = 0;
  virtual void DrawTextAlpha(const std::string &text, int x, int yTop,
                             const glm::vec4 &color)
  {
    DrawText(text, x, yTop, glm::vec3(color.r, color.g, color.b));
  }
  virtual void DrawTextCenteredInRect(const GuiRect &rect,
                                      const std::string &text,
                                      const glm::vec3 &color) = 0;
  virtual int MeasureTextWidth(const std::string &text) const = 0;
  virtual int MeasureTextHeight(const std::string &text = "Ag") const = 0;

  virtual void PushClipRect(const GuiRect &rect) = 0;
  virtual void PopClipRect() = 0;

  virtual int GetWindowWidth() const = 0;
  virtual int GetWindowHeight() const = 0;

  virtual void SetTextScale(float scale) = 0;
  virtual float GetTextScale() const = 0;
};

} // namespace cutum

#endif // IU_GUI_RENDERER_H
