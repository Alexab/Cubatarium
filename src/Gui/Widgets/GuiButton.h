#ifndef GUI_BUTTON_H
#define GUI_BUTTON_H

#include "Gui/Widgets/GuiWidget.h"
#include <functional>
#include <glm/glm.hpp>
#include <string>
#include <string_view>

namespace cutum
{

struct GuiTheme;

enum class GuiButtonState
{
  Normal,
  Hovered,
  Pressed,
  Disabled
};

class UGuiButton : public UGuiWidget
{
public:
  UGuiButton(const GuiTheme *theme, std::string label);

  void SetOnClick(std::function<void()> handler)
  {
    OnClick = std::move(handler);
  }
  const std::function<void()> &GetOnClick() const { return OnClick; }
  const GuiTheme *GetTheme() const { return Theme; }
  void SetLabel(const std::string &label) { Label = label; }
  void AssignLabel(std::string_view label) { Label.assign(label); }
  void ReserveLabel(size_t capacity) { Label.reserve(capacity); }
  const std::string &GetLabel() const { return Label; }
  void ClearPressState()
  {
    PressedInside = false;
    Dragged = false;
    State = GuiButtonState::Normal;
  }

  bool CanFocus() const override;
  bool Activate() override;

  void Draw(IUGuiRenderer &renderer) override;
  bool OnMouseDown(const GuiMouseEvent &event) override;
  bool OnMouseUp(const GuiMouseEvent &event) override;
  bool OnMouseMove(const GuiMouseEvent &event) override;
  void OnMouseLeave() override;

  int GetPreferredHeight() const override;

private:
  glm::vec4 StateColor() const;

  const GuiTheme *Theme;
  std::string Label;
  GuiButtonState State{GuiButtonState::Normal};
  bool PressedInside{false};
  int DownX{0};
  int DownY{0};
  bool Dragged{false};
  std::function<void()> OnClick;
};

} // namespace cutum

#endif
