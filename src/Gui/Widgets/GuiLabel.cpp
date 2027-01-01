#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Core/GuiTheme.h"

#include <algorithm>

namespace cutum
{

UGuiLabel::UGuiLabel(const GuiTheme *theme, std::string text)
    : Theme(theme), Text(std::move(text))
{
}

int UGuiLabel::GetPreferredHeight() const
{
  if (!Theme)
  {
    return UGuiWidget::GetPreferredHeight();
  }
  int lines = 1;
  for (char c : Text)
  {
    if (c == '\n')
    {
      ++lines;
    }
  }
  const int lineH = Theme->FontSizeBody + std::max(2, Theme->Padding / 2);
  return lines * lineH + Theme->Padding;
}

void UGuiLabel::Draw(IUGuiRenderer &renderer)
{
  if (!Visible || !Theme || Text.empty())
  {
    return;
  }
  if (InfoBadge)
  {
    renderer.PushClipRect(Bounds);
    const int pad = std::max(4, (Theme->Padding * 3) / 4);
    const int textW = renderer.MeasureTextWidth(Text);
    const int w = std::max(0, std::min(Bounds.W, textW + pad * 2));
    const int x = InfoBadgeAlignRight ? Bounds.X + Bounds.W - w : Bounds.X;
    const GuiRect box{x, Bounds.Y, w, Bounds.H};
    const glm::vec4 backdrop(Theme->TooltipBackground.r,
                             Theme->TooltipBackground.g,
                             Theme->TooltipBackground.b, 0.50f);
    renderer.DrawFilledRect(box, backdrop);
    const int textY = Bounds.Y + (Bounds.H - renderer.MeasureTextHeight()) / 2;
    renderer.DrawText(Text, x + pad, textY, Theme->TextPrimary);
    renderer.PopClipRect();
    return;
  }
  if (DrawBackground)
  {
    renderer.DrawFilledRect(Bounds, Theme->TooltipBackground);
  }
  const glm::vec3 &color =
      UseSecondaryColor ? Theme->TextSecondary : Theme->TextPrimary;
  int lineCount = 1;
  for (char c : Text)
  {
    if (c == '\n')
    {
      ++lineCount;
    }
  }
  const int lineH = Theme->FontSizeBody + std::max(2, Theme->Padding / 2);
  const int startX = Bounds.X + Theme->Padding;
  int y = Bounds.Y;
  if (TextAlign == GuiTextAlign::Center)
  {
    y = Bounds.Y + (Bounds.H - lineCount * lineH) / 2;
  }
  else if (lineCount == 1)
  {
    const int measuredH = renderer.MeasureTextHeight(Text);
    const int textH = measuredH > 0 ? measuredH : Theme->FontSizeBody;
    y = Bounds.Y + std::max(0, (Bounds.H - textH) / 2);
  }
  else
  {
    const int blockH = lineCount * lineH;
    const int maxTop = std::max(0, (Bounds.H - blockH) / 2);
    y = Bounds.Y + std::min(Theme->Padding / 2, maxTop);
  }

  size_t start = 0;
  while (start <= Text.size())
  {
    const size_t nl = Text.find('\n', start);
    const std::string line = Text.substr(
        start, nl == std::string::npos ? std::string::npos : nl - start);
    if (TextAlign == GuiTextAlign::Center)
    {
      const GuiRect lineRect =
          lineCount == 1 ? Bounds : GuiRect{Bounds.X, y, Bounds.W, lineH};
      renderer.DrawTextCenteredInRect(lineRect, line, color);
    }
    else
    {
      renderer.DrawText(line, startX, y, color);
    }
    if (nl == std::string::npos)
    {
      break;
    }
    start = nl + 1;
    y += lineH;
  }
}

} // namespace cutum
