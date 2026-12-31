#include "Gui/Widgets/GuiCheckList.h"
#include "Gui/Core/GuiFocus.h"
#include "Gui/Core/GuiKeyCodes.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Core/GuiTheme.h"

#include <algorithm>
#include <cstdlib>

namespace cutum
{

namespace
{

bool ContainsId(const std::vector<std::string> &ids, const std::string &id)
{
  return std::find(ids.begin(), ids.end(), id) != ids.end();
}

} // namespace

UGuiCheckList::UGuiCheckList(const GuiTheme *theme)
    : UGuiScrollableListBase(theme)
{
}

void UGuiCheckList::SetItems(std::vector<GuiCheckListItem> items)
{
  Items = std::move(items);
  if (FocusedIndex >= static_cast<int>(Items.size()))
  {
    FocusedIndex = Items.empty() ? -1 : 0;
  }
  ClampScroll();
  EnsureFocusedVisible();
  ApplyMinimumBounds();
}

void UGuiCheckList::SetCheckedIds(const std::vector<std::string> &ids)
{
  for (auto &item : Items)
  {
    item.Checked = ContainsId(ids, item.Id);
  }
  ApplyCheckedScrollPolicy();
}

void UGuiCheckList::ApplyCheckedScrollPolicy()
{
  int maxChecked = -1;
  for (size_t i = 0; i < Items.size(); ++i)
  {
    if (Items[i].Checked)
    {
      maxChecked = static_cast<int>(i);
    }
  }
  if (maxChecked < 0)
  {
    return;
  }
  const int count = static_cast<int>(Items.size());
  const int visibleRows = std::max(1, VisibleRowCount);
  if (maxChecked >= count - visibleRows)
  {
    ScrollToEnd();
  }
  else
  {
    FocusedIndex = maxChecked;
    EnsureFocusedVisible();
  }
}

std::vector<std::string> UGuiCheckList::GetCheckedIds() const
{
  std::vector<std::string> result;
  for (const auto &item : Items)
  {
    if (item.Checked)
    {
      result.push_back(item.Id);
    }
  }
  return result;
}

void UGuiCheckList::SetOnChanged(std::function<void()> handler)
{
  OnChanged = std::move(handler);
}

bool UGuiCheckList::MoveFocusedItem(int delta)
{
  if (Items.empty() || delta == 0)
  {
    return false;
  }
  if (FocusedIndex < 0)
  {
    FocusedIndex = 0;
  }
  const int target = FocusedIndex + delta;
  if (target < 0 || target >= static_cast<int>(Items.size()))
  {
    return false;
  }
  std::swap(Items[static_cast<size_t>(FocusedIndex)],
            Items[static_cast<size_t>(target)]);
  FocusedIndex = target;
  EnsureFocusedVisible();
  NotifyChanged();
  return true;
}

bool UGuiCheckList::CanFocus() const
{
  return Enabled && Visible && !Items.empty();
}

void UGuiCheckList::RevealFocused()
{
  if (FocusedIndex < 0 && !Items.empty())
  {
    FocusedIndex = 0;
    EnsureFocusedVisible();
  }
}

bool UGuiCheckList::Activate()
{
  if (!CanFocus())
  {
    return false;
  }
  if (FocusedIndex < 0)
  {
    FocusedIndex = 0;
  }
  return ToggleIndex(FocusedIndex);
}

void UGuiCheckList::EnsureFocusedVisible() { EnsureIndexVisible(FocusedIndex); }

void UGuiCheckList::Draw(IUGuiRenderer &renderer)
{
  if (!Visible || !Theme)
  {
    return;
  }
  renderer.DrawFilledRect(Bounds, Enabled ? Theme->ButtonNormal
                                          : Theme->ButtonDisabled);
  const GuiRect listArea = ListAreaRect();
  const int box = Theme->FontSizeBody;
  const int textH = renderer.MeasureTextHeight();
  const int textOffsetY = std::max(0, (RowHeight - textH) / 2);
  const glm::vec3 textColor =
      Enabled ? Theme->TextPrimary : Theme->TextSecondary;
  renderer.PushClipRect(listArea);
  int y = Bounds.Y - ScrollOffsetPx;
  for (size_t i = 0; i < Items.size(); ++i)
  {
    GuiRect row{Bounds.X, y, listArea.W, RowHeight};
    if (static_cast<int>(i) == FocusedIndex && HasFocusHighlight())
    {
      renderer.DrawFilledRect(row, Theme->ButtonHover);
    }
    else if (static_cast<int>(i) == HoverIndex && Enabled)
    {
      renderer.DrawFilledRect(
          row, glm::mix(Theme->ButtonNormal, Theme->ButtonHover, 0.45f));
    }
    const int boxY = row.Y + (row.H - box) / 2;
    GuiRect boxRect{row.X + Theme->Padding, boxY, box, box};
    renderer.DrawFilledRect(boxRect, Items[i].Checked ? Theme->ButtonHover
                                                      : Theme->ButtonNormal);
    renderer.DrawBorderRect(boxRect, Theme->PanelBorder,
                            Theme->BorderThickness);
    if (Items[i].Checked)
    {
      renderer.DrawTextCenteredInRect(boxRect, "x", textColor);
    }
    const int textX = boxRect.X + box + Theme->Padding;
    renderer.DrawText(Items[i].Label, textX, row.Y + textOffsetY, textColor);
    y += RowHeight;
  }
  renderer.PopClipRect();
  DrawScrollbar(renderer);
  renderer.DrawBorderRect(Bounds, Theme->PanelBorder, Theme->BorderThickness);
  if (HasFocusHighlight())
  {
    DrawWidgetFocusRing(renderer, *Theme, Bounds);
  }
}

bool UGuiCheckList::OnMouseDown(const GuiMouseEvent &event)
{
  if (!Visible || !Enabled || event.Button != GuiMouseButton::Left)
  {
    return false;
  }
  if (HandleScrollbarMouseDown(event))
  {
    return true;
  }
  if (!ListAreaRect().Contains(event.X, event.Y))
  {
    return false;
  }
  DragActive = true;
  DragMoved = false;
  ReorderDrag = false;
  const int reorderZoneW =
      Theme ? Theme->Padding * 2 + Theme->FontSizeBody + Theme->Padding : 40;
  DragStartedInReorderZone =
      MaxScrollY() <= 0 || (event.X - Bounds.X) <= reorderZoneW;
  DragStartY = event.Y;
  DragStartScroll = ScrollOffsetPx;
  PendingToggleIndex = RowIndexAtY(event.Y);
  return true;
}

bool UGuiCheckList::OnMouseMove(const GuiMouseEvent &event)
{
  if (HandleScrollbarMouseMove(event))
  {
    return true;
  }
  UpdateHoverIndex(event.X, event.Y);
  if (!DragActive)
  {
    return HoverIndex >= 0;
  }
  const int dy = event.Y - DragStartY;
  if (!DragMoved && std::abs(dy) > TouchSlopPx())
  {
    DragMoved = true;
    if (PendingToggleIndex >= 0 && DragStartedInReorderZone)
    {
      ReorderDrag = true;
    }
  }
  if (DragMoved && ReorderDrag && PendingToggleIndex >= 0 && !Items.empty())
  {
    const int localY = event.Y - Bounds.Y + ScrollOffsetPx;
    int targetIndex = localY / RowHeight;
    targetIndex =
        std::clamp(targetIndex, 0, static_cast<int>(Items.size()) - 1);
    if (targetIndex != PendingToggleIndex)
    {
      std::swap(Items[static_cast<size_t>(PendingToggleIndex)],
                Items[static_cast<size_t>(targetIndex)]);
      FocusedIndex = targetIndex;
      PendingToggleIndex = targetIndex;
      EnsureFocusedVisible();
      NotifyChanged();
    }
    return true;
  }
  if (DragMoved)
  {
    ScrollOffsetPx = DragStartScroll - dy;
    ClampScroll();
    return true;
  }
  return ListAreaRect().Contains(event.X, event.Y);
}

bool UGuiCheckList::OnMouseUp(const GuiMouseEvent &event)
{
  if (HandleScrollbarMouseUp())
  {
    return true;
  }
  if (!DragActive)
  {
    return false;
  }
  DragActive = false;
  ReorderDrag = false;
  if (!DragMoved && PendingToggleIndex >= 0)
  {
    FocusIndex(PendingToggleIndex);
    ToggleIndex(PendingToggleIndex);
  }
  PendingToggleIndex = -1;
  return ListAreaRect().Contains(event.X, event.Y) || DragMoved;
}

void UGuiCheckList::NotifyChanged()
{
  if (OnChanged)
  {
    OnChanged();
  }
}

bool UGuiCheckList::FocusIndex(int index)
{
  if (index < 0 || index >= static_cast<int>(Items.size()))
  {
    return false;
  }
  FocusedIndex = index;
  EnsureFocusedVisible();
  return true;
}

bool UGuiCheckList::ToggleIndex(int index)
{
  if (index < 0 || index >= static_cast<int>(Items.size()))
  {
    return false;
  }
  Items[static_cast<size_t>(index)].Checked =
      !Items[static_cast<size_t>(index)].Checked;
  NotifyChanged();
  return true;
}

bool UGuiCheckList::HandleKeyNavigation(const GuiKeyEvent &event)
{
  if (!Visible || Items.empty())
  {
    return false;
  }
  if (event.Action != GuiKeyAction::Press &&
      event.Action != GuiKeyAction::Repeat)
  {
    return false;
  }

  const int count = static_cast<int>(Items.size());
  int index = FocusedIndex < 0 ? 0 : FocusedIndex;
  const int pageRows = std::max(1, Bounds.H / RowHeight);

  switch (event.KeyCode)
  {
  case GuiKey::Up:
    if ((event.Mods & GuiKey::ModControl) != 0)
    {
      return MoveFocusedItem(-1);
    }
    index = std::max(0, index - 1);
    break;
  case GuiKey::Down:
    if ((event.Mods & GuiKey::ModControl) != 0)
    {
      return MoveFocusedItem(1);
    }
    index = std::min(count - 1, index + 1);
    break;
  case GuiKey::Home:
    index = 0;
    break;
  case GuiKey::End:
    index = count - 1;
    break;
  case GuiKey::PageUp:
    index = std::max(0, index - pageRows);
    break;
  case GuiKey::PageDown:
    index = std::min(count - 1, index + pageRows);
    break;
  default:
    return false;
  }

  return FocusIndex(index);
}

bool UGuiCheckList::OnKey(const GuiKeyEvent &event)
{
  if (HandleKeyNavigation(event))
  {
    return true;
  }
  return UGuiWidget::OnKey(event);
}

} // namespace cutum
