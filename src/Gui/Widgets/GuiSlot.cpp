#include "Gui/Widgets/GuiSlot.h"
#include "Core/Utf8Util.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Core/GuiTheme.h"

#include <algorithm>
#include <cmath>

namespace cutum
{

UGuiSlot::UGuiSlot(const GuiTheme *theme) : Theme(theme)
{
  const int size = SlotSizePx();
  Bounds.W = size;
  Bounds.H = size;
}

int UGuiSlot::SlotSizePx() const { return Theme ? Theme->HotbarSlotSize : 48; }

int UGuiSlot::DragThresholdPx() const
{
  return Theme ? Theme->SlotDragThresholdPx : 8;
}

int UGuiSlot::GetPreferredWidth() const { return SlotSizePx(); }
int UGuiSlot::GetPreferredHeight() const { return SlotSizePx(); }

void UGuiSlot::Draw(IUGuiRenderer &renderer)
{
  if (!Visible || !Theme)
  {
    return;
  }
  if (HasDrawClip && (Bounds.X >= DrawClip.X + DrawClip.W ||
                      Bounds.X + Bounds.W <= DrawClip.X ||
                      Bounds.Y >= DrawClip.Y + DrawClip.H ||
                      Bounds.Y + Bounds.H <= DrawClip.Y))
    return;
  renderer.DrawFilledRect(Bounds, Theme->SlotBackground);
  if (Selected)
  {
    renderer.DrawFilledRect(Bounds, Theme->SlotSelectedFill);
  }

  if (IconTexture != 0)
  {
    const int inset = Theme->SlotIconInset;
    const GuiRect iconRect{Bounds.X + inset, Bounds.Y + inset,
                           Bounds.W - inset * 2, Bounds.H - inset * 2};
    renderer.DrawTexturedRect(iconRect, IconTexture);
  }
  else if (!Label.empty())
  {
    const int maxW = std::max(4, Bounds.W - std::min(4, Theme->Padding));
    std::string text = Label;
    while (Utf8::CountCodepoints(text) > 1 && renderer.MeasureTextWidth(text) > maxW)
    {
      Utf8::PopLastCodepoint(text);
    }
    renderer.DrawTextCenteredInRect(Bounds, text, Theme->TextSecondary);
  }

  if (Selected)
  {
    renderer.DrawBorderRect(Bounds, Theme->SlotSelected,
                            Theme->SlotSelectedBorderThickness);
    const GuiRect inner = Bounds.Inset(2);
    renderer.DrawBorderRect(inner, Theme->SlotSelectedInner, 1);
  }
  else
  {
    renderer.DrawBorderRect(Bounds, Theme->PanelBorder, Theme->BorderThickness);
  }

  if (!CornerHint.empty())
  {
    const glm::vec3 textColor =
        Selected ? glm::vec3(0.95f, 0.95f, 0.95f) : Theme->TextSecondary;
    const int maxW = std::max(4, Bounds.W - Theme->Padding);
    std::string hint = CornerHint;
    while (Utf8::CountCodepoints(hint) > 1 && renderer.MeasureTextWidth(hint) > maxW)
    {
      Utf8::PopLastCodepoint(hint);
    }
    renderer.DrawText(hint, Bounds.X + Theme->Padding / 2,
                      Bounds.Y + Theme->Padding / 4, textColor);
  }

  if (Dimmed || Broken)
  {
    // Broken tools: red tint overlay (C3 UX).
    const glm::vec4 tint =
        Broken ? glm::vec4(0.85f, 0.12f, 0.1f, 0.45f) : Theme->SlotDisabledFill;
    renderer.DrawFilledRect(Bounds, tint);
  }

  if (!CountHint.empty())
  {
    const int width = renderer.MeasureTextWidth(CountHint);
    const int height = renderer.MeasureTextHeight(CountHint);
    const int x = Bounds.X + Bounds.W - width - 3;
    const int y = Bounds.Y + Bounds.H - height - 6;
    renderer.DrawFilledRect({x - 1, y, width + 2, height},
                            glm::vec4(0.f, 0.f, 0.f, .7f));
    renderer.DrawText(CountHint, x, y, Theme->TextPrimary);
  }

  if (WearProgress > 0.01f && WearProgress < 1.f)
  {
    const int barH = 3;
    const GuiRect track{Bounds.X + 2, Bounds.Y + Bounds.H - barH - 2,
                        Bounds.W - 4, barH};
    renderer.DrawFilledRect(track, glm::vec4(0.1f, 0.1f, 0.1f, 0.85f));
    const float remain = 1.f - WearProgress;
    const int fillW = static_cast<int>((Bounds.W - 4) * remain);
    glm::vec4 color{0.2f, 0.85f, 0.25f, 1.f};
    if (remain < 0.35f)
    {
      color = glm::vec4(0.9f, 0.2f, 0.15f, 1.f);
    }
    else if (remain < 0.65f)
    {
      color = glm::vec4(0.9f, 0.85f, 0.15f, 1.f);
    }
    renderer.DrawFilledRect({track.X, track.Y, fillW, barH}, color);
  }
}

bool UGuiSlot::OnMouseDown(const GuiMouseEvent &event)
{
  if (!Enabled || !Visible || !Bounds.Contains(event.X, event.Y))
  {
    return false;
  }
  Pressed = true;
  DragStarted = false;
  PressX = event.X;
  PressY = event.Y;
  return true;
}

bool UGuiSlot::OnMouseUp(const GuiMouseEvent &event)
{
  if (!Enabled || !Pressed)
  {
    return false;
  }
  const int dx = event.X - PressX;
  const int dy = event.Y - PressY;
  const int threshold = DragThresholdPx();
  const bool isClickGesture = (dx * dx + dy * dy) <= (threshold * threshold);
  if (isClickGesture && !DragStarted && Bounds.Contains(event.X, event.Y) &&
      OnActivate)
  {
    auto click = event;
    const auto now = std::chrono::steady_clock::now();
    click.ClickCount = now - LastClick < std::chrono::milliseconds(300) ? 2 : 1;
    LastClick = now;
    OnActivate(click);
  }
  else if (isClickGesture && !DragStarted &&
           event.Button == GuiMouseButton::Left && OnClick)
  {
    OnClick();
  }
  Pressed = false;
  DragStarted = false;
  return true;
}

bool UGuiSlot::OnMouseMove(const GuiMouseEvent &event)
{
  if (!Pressed || DragStarted)
  {
    return Pressed;
  }
  const int dx = event.X - PressX;
  const int dy = event.Y - PressY;
  const int threshold = DragThresholdPx();
  if ((dx * dx + dy * dy) > (threshold * threshold))
  {
    DragStarted = true;
    if (OnBeginDrag)
    {
      OnBeginDrag();
    }
  }
  return true;
}

} // namespace cutum
