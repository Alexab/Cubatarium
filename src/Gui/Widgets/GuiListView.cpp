#include "Gui/Widgets/GuiListView.h"
#include "Gui/Core/GuiFocus.h"
#include "Gui/Core/GuiKeyCodes.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Core/GuiTheme.h"

#include <algorithm>
#include <cstdlib>

namespace cutum
{

UGuiListView::UGuiListView(const GuiTheme *theme)
    : UGuiScrollableListBase(theme)
{
}

void UGuiListView::SetItems(std::vector<std::string> items)
{
  Items = std::move(items);
  BorrowedItems = nullptr;
  RefreshItems();
}

void UGuiListView::BorrowItems(const std::vector<std::string> &items)
{
  std::vector<std::string>().swap(Items);
  BorrowedItems = &items;
  RefreshItems();
}

void UGuiListView::RefreshItems()
{
  if (SelectedIndex >= static_cast<int>(CurrentItems().size()))
  {
    SelectedIndex = CurrentItems().empty() ? -1 : 0;
  }
  ClampScroll();
  ApplySelectionScrollPolicy();
  ApplyMinimumBounds();
}

void UGuiListView::SetSelectedIndex(int index)
{
  SelectedIndex = index;
  ApplySelectionScrollPolicy();
}

void UGuiListView::SetOnSelectionChanged(std::function<void(int)> handler)
{
  OnSelectionChanged = std::move(handler);
}

void UGuiListView::SetOnItemActivated(std::function<void(int)> handler)
{
  OnItemActivated = std::move(handler);
}

bool UGuiListView::CanFocus() const
{
  return Enabled && Visible && !CurrentItems().empty();
}

bool UGuiListView::Activate()
{
  if (!CanFocus() || SelectedIndex < 0 ||
      SelectedIndex >= static_cast<int>(CurrentItems().size()))
  {
    return false;
  }
  if (OnItemActivated)
  {
    OnItemActivated(SelectedIndex);
    return true;
  }
  return false;
}

void UGuiListView::RevealFocused()
{
  if (SelectedIndex < 0 && !CurrentItems().empty())
  {
    SelectedIndex = 0;
    ApplySelectionScrollPolicy();
  }
}

void UGuiListView::EnsureSelectedVisible()
{
  EnsureIndexVisible(SelectedIndex);
}

void UGuiListView::ApplySelectionScrollPolicy()
{
  if (SelectedIndex < 0 || CurrentItems().empty())
  {
    return;
  }
  const int count = static_cast<int>(CurrentItems().size());
  const int visibleRows = std::max(1, Bounds.H / RowHeight);
  if (SelectedIndex >= count - visibleRows)
  {
    ScrollToEnd();
  }
  else
  {
    EnsureSelectedVisible();
  }
}

void UGuiListView::Draw(IUGuiRenderer &renderer)
{
  if (!Visible || !Theme)
  {
    return;
  }
  renderer.DrawFilledRect(Bounds, Enabled ? Theme->ButtonNormal
                                          : Theme->ButtonDisabled);
  const GuiRect listArea = ListAreaRect();
  renderer.PushClipRect(listArea);
  const auto &items = CurrentItems();
  const int textH = renderer.MeasureTextHeight();
  const int textOffsetY = std::max(0, (RowHeight - textH) / 2);
  const glm::vec3 textColor =
      Enabled ? Theme->TextPrimary : Theme->TextSecondary;
  int y = Bounds.Y - ScrollOffsetPx;
  for (size_t i = 0; i < items.size(); ++i)
  {
    GuiRect row{Bounds.X, y, listArea.W, RowHeight};
    if (static_cast<int>(i) == SelectedIndex)
    {
      renderer.DrawFilledRect(row, Theme->ButtonHover);
    }
    else if (static_cast<int>(i) == HoverIndex && Enabled)
    {
      renderer.DrawFilledRect(
          row, glm::mix(Theme->ButtonNormal, Theme->ButtonHover, 0.45f));
    }
    renderer.DrawText(items[i], row.X + Theme->Padding, row.Y + textOffsetY,
                      textColor);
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

bool UGuiListView::OnMouseDown(const GuiMouseEvent &event)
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
  DragStartY = event.Y;
  DragStartScroll = ScrollOffsetPx;
  PendingSelectIndex = RowIndexAtY(event.Y);
  PendingDoubleClick = event.ClickCount >= 2 && PendingSelectIndex >= 0;
  return true;
}

bool UGuiListView::OnMouseMove(const GuiMouseEvent &event)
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
  }
  if (DragMoved)
  {
    ScrollOffsetPx = DragStartScroll - dy;
    ClampScroll();
    return true;
  }
  return ListAreaRect().Contains(event.X, event.Y);
}

bool UGuiListView::OnMouseUp(const GuiMouseEvent &event)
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
  const bool doubleClick = PendingDoubleClick;
  const int pending = PendingSelectIndex;
  PendingSelectIndex = -1;
  PendingDoubleClick = false;
  if (!DragMoved && pending >= 0)
  {
    SelectIndex(pending);
    if (doubleClick && OnItemActivated)
    {
      OnItemActivated(pending);
    }
  }
  return ListAreaRect().Contains(event.X, event.Y) || DragMoved;
}

bool UGuiListView::SelectIndex(int index)
{
  if (index < 0 || index >= static_cast<int>(CurrentItems().size()))
  {
    return false;
  }
  if (SelectedIndex != index)
  {
    SelectedIndex = index;
    if (OnSelectionChanged)
    {
      OnSelectionChanged(index);
    }
  }
  ApplySelectionScrollPolicy();
  return true;
}

bool UGuiListView::HandleKeyNavigation(const GuiKeyEvent &event)
{
  if (!AcceptKeyNavigation || !Visible || CurrentItems().empty())
  {
    return false;
  }
  if (event.Action != GuiKeyAction::Press &&
      event.Action != GuiKeyAction::Repeat)
  {
    return false;
  }

  const int count = static_cast<int>(CurrentItems().size());
  int index = SelectedIndex < 0 ? 0 : SelectedIndex;
  const int pageRows = std::max(1, Bounds.H / RowHeight);

  switch (event.KeyCode)
  {
  case GuiKey::Up:
    index = std::max(0, index - 1);
    break;
  case GuiKey::Down:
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

  return SelectIndex(index);
}

bool UGuiListView::OnKey(const GuiKeyEvent &event)
{
  if (HandleKeyNavigation(event))
  {
    return true;
  }
  return UGuiWidget::OnKey(event);
}

} // namespace cutum
