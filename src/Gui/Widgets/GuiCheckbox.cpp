#include "Gui/Widgets/GuiCheckbox.h"
#include "Gui/Core/GuiFocus.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Core/GuiTheme.h"

namespace cutum
{

UGuiCheckbox::UGuiCheckbox(const GuiTheme *theme, std::string label)
    : Theme(theme), Label(std::move(label))
{
}

int UGuiCheckbox::GetPreferredHeight() const
{
  return Theme ? Theme->FontSizeBody + Theme->Padding : 24;
}

bool UGuiCheckbox::CanFocus() const { return Enabled && Visible; }

bool UGuiCheckbox::Activate()
{
  if (!CanFocus())
  {
    return false;
  }
  Checked = !Checked;
  if (OnChanged)
  {
    OnChanged(Checked);
  }
  return true;
}

void UGuiCheckbox::Draw(IUGuiRenderer &renderer)
{
  if (!Visible || !Theme)
  {
    return;
  }
  const int box = Theme->FontSizeBody;
  GuiRect boxRect{Bounds.X, Bounds.Y + (Bounds.H - box) / 2, box, box};
  const glm::vec4 boxFill = !Enabled ? Theme->ButtonDisabled
                            : Checked ? Theme->ButtonHover
                                      : Theme->ButtonNormal;
  const glm::vec3 textColor = Enabled ? Theme->TextPrimary : Theme->TextSecondary;
  renderer.DrawFilledRect(boxRect, boxFill);
  renderer.DrawBorderRect(boxRect, Theme->PanelBorder, Theme->BorderThickness);
  if (Checked)
  {
    renderer.DrawTextCenteredInRect(boxRect, "x", textColor);
  }
  const int textH = renderer.MeasureTextHeight();
  const int textY = Bounds.Y + std::max(0, (Bounds.H - textH) / 2);
  renderer.DrawText(Label, Bounds.X + box + Theme->Padding, textY, textColor);
  if (HasFocusHighlight())
  {
    DrawWidgetFocusRing(renderer, *Theme, Bounds);
  }
}

void UGuiCheckbox::OnMouseLeave()
{
  if (Hovered)
  {
    Hovered = false;
    if (OnDescriptionHover)
    {
      OnDescriptionHover(std::string{});
    }
  }
}

bool UGuiCheckbox::OnMouseDown(const GuiMouseEvent &event)
{
  if (!Enabled || !Visible || !Bounds.Contains(event.X, event.Y))
  {
    return false;
  }
  if (event.Button != GuiMouseButton::Left)
  {
    return false;
  }
  return Activate();
}

bool UGuiCheckbox::OnMouseMove(const GuiMouseEvent &event)
{
  if (!Visible || Description.empty() || !OnDescriptionHover)
  {
    return false;
  }
  const bool inside = Bounds.Contains(event.X, event.Y);
  if (inside == Hovered)
  {
    return inside;
  }
  Hovered = inside;
  OnDescriptionHover(inside ? Description : std::string{});
  return inside;
}

} // namespace cutum
