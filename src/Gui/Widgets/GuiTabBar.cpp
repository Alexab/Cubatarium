#include "Gui/Widgets/GuiTabBar.h"
#include "Gui/Core/GuiFocus.h"
#include "Gui/Core/GuiKeyCodes.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Core/GuiTheme.h"
#include <algorithm>

namespace cutum
{

UGuiTabBar::UGuiTabBar(const GuiTheme *theme) : Theme(theme) {}

void UGuiTabBar::SetTabs(std::vector<std::string> labels)
{
  Labels = std::move(labels);
  if (Enabled.size() != Labels.size())
  {
    Enabled.assign(Labels.size(), true);
  }
  if (ActiveTab >= static_cast<int>(Labels.size()))
  {
    ActiveTab = Labels.empty() ? 0 : static_cast<int>(Labels.size()) - 1;
  }
}

void UGuiTabBar::SetTabEnabled(std::vector<bool> enabled)
{
  Enabled = std::move(enabled);
  if (Enabled.size() < Labels.size())
  {
    Enabled.resize(Labels.size(), true);
  }
}

void UGuiTabBar::SetTabs(std::vector<std::string> labels, std::vector<bool> enabled)
{
  enabled.resize(labels.size(), true);
  Labels.swap(labels);
  Enabled.swap(enabled);
  if (ActiveTab >= static_cast<int>(Labels.size()))
    ActiveTab = Labels.empty() ? 0 : static_cast<int>(Labels.size()) - 1;
}

void UGuiTabBar::SetActiveTab(int tab)
{
  if (tab >= 0 && tab < static_cast<int>(Labels.size()))
  {
    ActiveTab = tab;
  }
}

void UGuiTabBar::SetTabEnabled(size_t index, bool enabled)
{
  if (index < Enabled.size())
    Enabled[index] = enabled;
}

void UGuiTabBar::SetOnTabChanged(std::function<void(int)> handler)
{
  OnTabChanged = std::move(handler);
}

int UGuiTabBar::GetPreferredHeight() const
{
  return Theme ? Theme->FontSizeBody + Theme->Padding * 2 : 28;
}

bool UGuiTabBar::CanFocus() const
{
  return IsEnabled() && Visible && !Labels.empty();
}

GuiRect UGuiTabBar::TabRect(size_t index) const
{
  if (Labels.empty() || index >= Labels.size())
  {
    return {0, 0, 0, 0};
  }
  const int count = static_cast<int>(Labels.size());
  const int baseW = Bounds.W / count;
  const int rem = Bounds.W % count;
  const int i = static_cast<int>(index);
  const int x = Bounds.X + i * baseW + std::min(i, rem);
  const int w = std::max(1, baseW + (i < rem ? 1 : 0));
  return {x, Bounds.Y, w, Bounds.H};
}

int UGuiTabBar::TabIndexAt(int x, int y) const
{
  if (!Bounds.Contains(x, y) || Labels.empty())
  {
    return -1;
  }
  for (size_t i = 0; i < Labels.size(); ++i)
  {
    if (TabRect(i).Contains(x, y))
    {
      return static_cast<int>(i);
    }
  }
  return -1;
}

bool UGuiTabBar::SelectTab(int index)
{
  if (index < 0 || index >= static_cast<int>(Labels.size()))
  {
    return false;
  }
  if (index < static_cast<int>(Enabled.size()) &&
      !Enabled[static_cast<size_t>(index)])
  {
    return false;
  }
  ActiveTab = index;
  if (OnTabChanged)
  {
    OnTabChanged(index);
  }
  return true;
}

void UGuiTabBar::Draw(IUGuiRenderer &renderer)
{
  if (!Visible || !Theme || Labels.empty())
  {
    return;
  }
  for (size_t i = 0; i < Labels.size(); ++i)
  {
    const GuiRect tabRect = TabRect(i);
    const bool enabled = i >= Enabled.size() || Enabled[i];
    const bool active = static_cast<int>(i) == ActiveTab;
    const bool hovered = static_cast<int>(i) == HoverTab;
    glm::vec4 color = Theme->ButtonNormal;
    if (!enabled)
    {
      color = Theme->ButtonDisabled;
    }
    else if (active)
    {
      color = Theme->ButtonHover;
    }
    else if (hovered)
    {
      color = glm::mix(Theme->ButtonNormal, Theme->ButtonHover, 0.5f);
    }
    renderer.DrawFilledRect(tabRect, color);
    renderer.DrawBorderRect(tabRect, Theme->PanelBorder, Theme->BorderThickness);
    if (active && enabled)
    {
      const int accentH = std::max(2, Theme->FocusRingThickness);
      renderer.DrawFilledRect(
          {tabRect.X, tabRect.Y + tabRect.H - accentH, tabRect.W, accentH},
          Theme->SlotSelected);
    }
    const glm::vec3 text = enabled ? Theme->TextPrimary : Theme->TextSecondary;
    std::string label = Labels[i];
    const int maxWidth = std::max(1, tabRect.W - Theme->Padding * 2);
    if (renderer.MeasureTextWidth(label) > maxWidth)
    {
      while (!label.empty() &&
             renderer.MeasureTextWidth(label + "...") > maxWidth)
      {
        size_t end = label.size() - 1;
        while (end > 0 &&
               (static_cast<unsigned char>(label[end]) & 0xc0) == 0x80)
          --end;
        label.erase(end);
      }
      label += "...";
    }
    renderer.PushClipRect(tabRect);
    renderer.DrawTextCenteredInRect(tabRect, label, text);
    renderer.PopClipRect();
  }
  if (HasFocusHighlight())
  {
    DrawWidgetFocusRing(renderer, *Theme, Bounds);
  }
}

bool UGuiTabBar::OnMouseDown(const GuiMouseEvent &event)
{
  if (!Visible || !IsEnabled() || event.Button != GuiMouseButton::Left ||
      Labels.empty())
  {
    return false;
  }
  const int index = TabIndexAt(event.X, event.Y);
  if (index >= 0)
  {
    SelectTab(index);
    return true;
  }
  return false;
}

bool UGuiTabBar::OnMouseMove(const GuiMouseEvent &event)
{
  if (!Visible)
  {
    return false;
  }
  HoverTab = TabIndexAt(event.X, event.Y);
  return HoverTab >= 0;
}

void UGuiTabBar::OnMouseLeave()
{
  HoverTab = -1;
}

bool UGuiTabBar::OnKey(const GuiKeyEvent &event)
{
  if (!Visible || !IsEnabled() || Labels.empty())
  {
    return false;
  }
  if (event.Action != GuiKeyAction::Press &&
      event.Action != GuiKeyAction::Repeat)
  {
    return false;
  }
  int dir = 0;
  if (event.KeyCode == GuiKey::Left)
  {
    dir = -1;
  }
  else if (event.KeyCode == GuiKey::Right)
  {
    dir = 1;
  }
  else
  {
    return false;
  }
  const int count = static_cast<int>(Labels.size());
  for (int step = 1; step < count; ++step)
  {
    const int candidate = (ActiveTab + dir * step + count) % count;
    if (SelectTab(candidate))
    {
      return true;
    }
  }
  return false;
}

} // namespace cutum
