#include "Gui/Widgets/GuiScrollableListBase.h"

#include "Gui/Core/GuiListScrollMixin.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Interfaces/IUGuiRenderer.h"

#include <algorithm>

namespace cutum
{

UGuiScrollableListBase::UGuiScrollableListBase(const GuiTheme *theme)
    : Theme(theme)
{
  RowHeight = ComputeRowHeight();
  ApplyMinimumBounds();
}

int UGuiScrollableListBase::ComputeRowHeightForTheme(const GuiTheme *theme)
{
  return theme ? theme->FontSizeBody + std::max(8, theme->Padding) : 24;
}

int UGuiScrollableListBase::ComputeRowHeight() const
{
  return ComputeRowHeightForTheme(Theme);
}

int UGuiScrollableListBase::ScrollbarWidthPx() const
{
  return Theme ? Theme->ScrollbarWidth : 10;
}

int UGuiScrollableListBase::TouchSlopPx() const
{
  return Theme ? Theme->TouchDragSlopPx : 14;
}

void UGuiScrollableListBase::SetVisibleRowCount(int rows)
{
  VisibleRowCount = std::max(1, rows);
  ApplyMinimumBounds();
}

int UGuiScrollableListBase::MinHeight() const
{
  const int rowH = ComputeRowHeight();
  return std::max(rowH, VisibleRowCount * rowH);
}

void UGuiScrollableListBase::ApplyMinimumBounds()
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

void UGuiScrollableListBase::SetBounds(const GuiRect &bounds)
{
  RowHeight = ComputeRowHeight();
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

void UGuiScrollableListBase::UpdateLayout(const GuiRect &parentClientArea)
{
  (void)parentClientArea;
  ApplyMinimumBounds();
}

int UGuiScrollableListBase::GetPreferredHeight() const { return MinHeight(); }

bool UGuiScrollableListBase::ConsumesScrollDragAt(int x, int y) const
{
  if (!Visible || MaxScrollY() <= 0)
  {
    return false;
  }
  return ListAreaRect().Contains(x, y) || ScrollbarTrackRect().Contains(x, y);
}

int UGuiScrollableListBase::ContentHeight() const
{
  return static_cast<int>(GetItemCount()) * RowHeight;
}

int UGuiScrollableListBase::MaxScrollY() const
{
  return GuiListScrollMixin::MaxScrollY(ContentHeight(), Bounds.H);
}

void UGuiScrollableListBase::ClampScroll()
{
  GuiListScrollMixin::ClampScroll(ScrollOffsetPx, MaxScrollY());
}

void UGuiScrollableListBase::ScrollToEnd()
{
  ScrollOffsetPx = MaxScrollY();
  ClampScroll();
}

void UGuiScrollableListBase::EnsureIndexVisible(int index)
{
  if (index < 0 || GetItemCount() == 0)
  {
    return;
  }
  const int rowTop = index * RowHeight;
  const int rowBottom = rowTop + RowHeight;
  GuiListScrollMixin::ScrollRowIntoView(rowTop, rowBottom, Bounds.H,
                                        ScrollOffsetPx);
  ClampScroll();
}

GuiRect UGuiScrollableListBase::ScrollbarTrackRect() const
{
  return GuiListScrollMixin::ScrollbarTrackRect(Bounds, ScrollbarWidthPx(),
                                                MaxScrollY());
}

GuiRect UGuiScrollableListBase::ScrollbarThumbRect() const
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

GuiRect UGuiScrollableListBase::ListAreaRect() const
{
  const int bar = MaxScrollY() > 0 ? ScrollbarWidthPx() : 0;
  return {Bounds.X, Bounds.Y, std::max(0, Bounds.W - bar), Bounds.H};
}

void UGuiScrollableListBase::DrawScrollbar(IUGuiRenderer &renderer)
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

GuiScrollbarMetrics UGuiScrollableListBase::BuildScrollbarMetrics() const
{
  GuiScrollbarMetrics metrics;
  metrics.Track = ScrollbarTrackRect();
  metrics.Thumb = ScrollbarThumbRect();
  metrics.ViewportH = Bounds.H;
  metrics.MaxScroll = MaxScrollY();
  metrics.ScrollY = ScrollOffsetPx;
  return metrics;
}

bool UGuiScrollableListBase::HandleScrollbarMouseDown(
    const GuiMouseEvent &event)
{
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
  return false;
}

bool UGuiScrollableListBase::HandleScrollbarMouseMove(
    const GuiMouseEvent &event)
{
  if (!ScrollbarController.IsDragging())
  {
    return false;
  }
  const GuiScrollbarMetrics metrics = BuildScrollbarMetrics();
  ScrollOffsetPx = ScrollbarController.ScrollFromThumbDrag(metrics, event.Y);
  ClampScroll();
  return true;
}

bool UGuiScrollableListBase::HandleScrollbarMouseUp()
{
  if (!ScrollbarController.IsDragging())
  {
    return false;
  }
  ScrollbarController.EndDrag();
  return true;
}

int UGuiScrollableListBase::RowIndexAtY(int y) const
{
  const int localY = y - Bounds.Y + ScrollOffsetPx;
  const int idx = localY / RowHeight;
  return (idx >= 0 && idx < static_cast<int>(GetItemCount())) ? idx : -1;
}

void UGuiScrollableListBase::UpdateHoverIndex(int x, int y)
{
  HoverIndex = ListAreaRect().Contains(x, y) ? RowIndexAtY(y) : -1;
}

void UGuiScrollableListBase::OnMouseLeave() { HoverIndex = -1; }

bool UGuiScrollableListBase::OnScroll(const GuiScrollEvent &event)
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

bool UGuiScrollableListBase::ScrollAtPoint(int x, int y,
                                           const GuiScrollEvent &event)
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
