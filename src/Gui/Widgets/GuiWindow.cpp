#include "Gui/Widgets/GuiWindow.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Core/GuiTheme.h"

namespace cutum
{

UGuiWindow::UGuiWindow(const GuiTheme *theme, std::string title)
    : UGuiPanel(theme), Title(std::move(title))
{
}

void UGuiWindow::SetTitle(std::string_view prefix, std::string_view suffix)
{
  Title.reserve(prefix.size() + suffix.size());
  Title.assign(prefix);
  Title.append(suffix);
}

GuiRect UGuiWindow::GetClientArea() const
{
  if (!ChromeVisible)
    return Bounds;
  const int title_h = Theme ? Theme->TitleBarHeight : 24;
  return {Bounds.X, Bounds.Y + title_h, Bounds.W,
          std::max(0, Bounds.H - title_h)};
}

void UGuiWindow::Draw(IUGuiRenderer &renderer)
{
  if (!Visible || !Theme)
  {
    return;
  }
  if (!ChromeVisible)
  {
    UGuiWidget::Draw(renderer);
    return;
  }
  if (DrawBackground)
  {
    renderer.DrawFilledRect(Bounds, Theme->PanelBackground);
    renderer.DrawBorderRect(Bounds, Theme->PanelBorder, Theme->BorderThickness);
  }
  const int title_h = Theme->TitleBarHeight;
  const GuiRect titleBar{Bounds.X, Bounds.Y, Bounds.W, title_h};
  renderer.DrawFilledRect(titleBar, Theme->ButtonPressed);
  const int measuredH = renderer.MeasureTextHeight(Title);
  const int titleTextH = measuredH > 0 ? measuredH : Theme->FontSizeBody;
  const int titleTextY =
      titleBar.Y + std::max(0, (title_h - titleTextH) / 2);
  renderer.DrawText(Title, titleBar.X + Theme->Padding, titleTextY,
                    Theme->TextPrimary);

  const GuiRect client = GetClientArea();
  const bool clipClient = client.W > 0 && client.H > 0;
  if (clipClient)
  {
    renderer.PushClipRect(client);
  }
  UGuiWidget::Draw(renderer);
  if (clipClient)
  {
    renderer.PopClipRect();
  }
}

} // namespace cutum
