#include "Gui/Widgets/GuiListView.h"
#include "Gui/Core/GuiFocus.h"
#include "Gui/Core/GuiListScrollMixin.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Core/GuiScrollbarController.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Core/GuiTypes.h"

#include "Gui/Core/GuiKeyCodes.h"
#include <algorithm>

namespace cutum
{

namespace
{

int ComputeListRowHeight(const GuiTheme *theme)
{
  return theme ? theme->FontSizeBody + std::max(4, theme->Padding / 2) : 20;
}

} // namespace

UGuiListView::UGuiListView(const GuiTheme *theme) : Theme(theme)
{
  RowHeight = ComputeListRowHeight(Theme);
  ApplyMinimumBounds();
}

int UGuiListView::ScrollbarWidthPx() const
{
  return Theme ? Theme->ScrollbarWidth : 10;
}

int UGuiListView::TouchSlopPx() const
{
  return Theme ? Theme->TouchDragSlopPx : 14;
}

void UGuiListView::SetVisibleRowCount(int rows)
{
  VisibleRowCount = std::max(1, rows);
  ApplyMinimumBounds();
}

int UGuiListView::MinHeight() const
{
  const int rowH = ComputeListRowHeight(Theme);
  return std::max(rowH, VisibleRowCount * rowH);
}

void UGuiListView::ApplyMinimumBounds()
{
  const int minH = MinHeight();
  if (HasLayoutBounds)
  {
    LayoutBounds.H = std::max(LayoutBounds.H, minH);
    Bounds = LayoutBounds;
    return;
  }
  if (Bounds.H < minH)
  {
    Bounds.H = minH;
  }
  if (Bounds.W < 1)
  {
    Bounds.W = 1;
  }
}

void UGuiListView::SetBounds(const GuiRect &bounds)
{
  RowHeight = ComputeListRowHeight(Theme);
  GuiRect b = bounds;
  const int minH = MinHeight();
  if (b.H < minH)
  {
    b.H = minH;
  }
  b.W = std::max(1, b.W);
  UGuiWidget::SetBounds(b);
  LayoutBounds = b;
  HasLayoutBounds = true;
}

void UGuiListView::UpdateLayout(const GuiRect &parentClientArea)
{
  (void)parentClientArea;
  ApplyMinimumBounds();
}

int UGuiListView::GetPreferredHeight() const { return MinHeight(); }

bool UGuiListView::ConsumesScrollDragAt(int x, int y) const
{
  if (!Visible || MaxScrollY() <= 0)
  {
    return false;
  }
  return ListAreaRect().Contains(x, y) || ScrollbarTrackRect().Contains(x, y);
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

int UGuiListView::ContentHeight() const
{
  return static_cast<int>(CurrentItems().size()) * RowHeight;
}

int UGuiListView::MaxScrollY() const
{
  return GuiListScrollMixin::MaxScrollY(ContentHeight(), Bounds.H);
}

void UGuiListView::ClampScroll()
{
  GuiListScrollMixin::ClampScroll(ScrollOffsetPx, MaxScrollY());
}

void UGuiListView::ScrollToEnd()
{
  ScrollOffsetPx = MaxScrollY();
  ClampScroll();
}

void UGuiListView::EnsureSelectedVisible()
{
  if (SelectedIndex < 0 || CurrentItems().empty())
  {
    return;
  }
  const int rowTop = SelectedIndex * RowHeight;
  const int rowBottom = rowTop + RowHeight;
  GuiListScrollMixin::ScrollRowIntoView(rowTop, rowBottom, Bounds.H,
                                        ScrollOffsetPx);
  ClampScroll();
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

GuiRect UGuiListView::ScrollbarTrackRect() const
{
  return GuiListScrollMixin::ScrollbarTrackRect(Bounds, ScrollbarWidthPx(),
                                                MaxScrollY());
}

GuiRect UGuiListView::ScrollbarThumbRect() const
{
  const GuiRect track = ScrollbarTrackRect();
  if (track.H <= 0)
  {
    return track;
  }
  const int contentH = ContentHeight();
  const float ratio =
      static_cast<float>(Bounds.H) / static_cast<float>(contentH);
  const int thumbH = std::max(16, static_cast<int>(track.H * ratio));
  const int maxScroll = MaxScrollY();
  if (maxScroll > 0)
  {
    const int thumbY =
        track.Y + (ScrollOffsetPx * (track.H - thumbH)) / maxScroll;
    return {track.X + 1, thumbY, track.W - 2, thumbH};
  }
  return {track.X + 1, track.Y, track.W - 2, thumbH};
}

GuiRect UGuiListView::ListAreaRect() const
{
  const int bar = MaxScrollY() > 0 ? ScrollbarWidthPx() : 0;
  return {Bounds.X, Bounds.Y, std::max(0, Bounds.W - bar), Bounds.H};
}

void UGuiListView::DrawScrollbar(IUGuiRenderer &renderer)
{
  if (!Theme || MaxScrollY() <= 0)
  {
    return;
  }
  const GuiRect track = ScrollbarTrackRect();
  renderer.DrawFilledRect(track, Theme->ButtonNormal);
  renderer.DrawFilledRect(ScrollbarThumbRect(), Theme->ButtonHover);
  renderer.DrawBorderRect(track, Theme->PanelBorder, Theme->BorderThickness);
}

GuiScrollbarMetrics UGuiListView::BuildScrollbarMetrics() const
{
  GuiScrollbarMetrics metrics;
  metrics.Track = ScrollbarTrackRect();
  metrics.Thumb = ScrollbarThumbRect();
  metrics.ViewportH = Bounds.H;
  metrics.MaxScroll = MaxScrollY();
  metrics.ScrollY = ScrollOffsetPx;
  return metrics;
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

  const GuiScrollbarMetrics metrics = BuildScrollbarMetrics();
  const GuiScrollbarHit hit =
      ScrollbarController.HitTest(metrics, event.X, event.Y);
  if (hit == GuiScrollbarHit::Thumb)
  {
    ScrollbarController.BeginThumbDrag(metrics, event.Y);
    return true;
  }
  if (hit == GuiScrollbarHit::TrackAbove || hit == GuiScrollbarHit::TrackBelow)
  {
    ScrollOffsetPx =
        ScrollbarController.ScrollFromTrackClick(metrics, hit, event.Y);
    ClampScroll();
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
  const int localY = event.Y - Bounds.Y + ScrollOffsetPx;
  PendingSelectIndex = localY / RowHeight;
  if (PendingSelectIndex < 0 ||
      PendingSelectIndex >= static_cast<int>(CurrentItems().size()))
  {
    PendingSelectIndex = -1;
  }
  PendingDoubleClick = event.ClickCount >= 2 && PendingSelectIndex >= 0;
  return true;
}

bool UGuiListView::OnMouseMove(const GuiMouseEvent &event)
{
  if (ScrollbarController.IsDragging())
  {
    const GuiScrollbarMetrics metrics = BuildScrollbarMetrics();
    ScrollOffsetPx = ScrollbarController.ScrollFromThumbDrag(metrics, event.Y);
    ClampScroll();
    return true;
  }
  if (ListAreaRect().Contains(event.X, event.Y))
  {
    const int localY = event.Y - Bounds.Y + ScrollOffsetPx;
    const int idx = localY / RowHeight;
    HoverIndex =
        (idx >= 0 && idx < static_cast<int>(CurrentItems().size())) ? idx : -1;
  }
  else
  {
    HoverIndex = -1;
  }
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

void UGuiListView::OnMouseLeave()
{
  HoverIndex = -1;
}

bool UGuiListView::OnMouseUp(const GuiMouseEvent &event)
{
  if (ScrollbarController.IsDragging())
  {
    ScrollbarController.EndDrag();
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

bool UGuiListView::OnScroll(const GuiScrollEvent &event)
{
  if (!Visible || Bounds.H <= 0 || MaxScrollY() <= 0)
  {
    return false;
  }
  const int before = ScrollOffsetPx;
  ScrollOffsetPx -= static_cast<int>(event.Yoffset * RowHeight);
  ClampScroll();
  return ScrollOffsetPx != before;
}

bool UGuiListView::ScrollAtPoint(int x, int y, const GuiScrollEvent &event)
{
  if (!Visible)
  {
    return false;
  }
  if (!ListAreaRect().Contains(x, y) && !ScrollbarTrackRect().Contains(x, y))
  {
    return false;
  }
  return OnScroll(event);
}

} // namespace cutum
