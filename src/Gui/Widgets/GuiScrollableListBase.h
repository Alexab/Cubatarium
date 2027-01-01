#ifndef GUI_SCROLLABLE_LIST_BASE_H
#define GUI_SCROLLABLE_LIST_BASE_H

#include "Gui/Core/GuiScrollbarController.h"
#include "Gui/Widgets/GuiWidget.h"
#include <cstddef>

namespace cutum
{

struct GuiTheme;
class IUGuiRenderer;

/// Shared scrolling, scrollbar hit-testing/rendering, and row-layout base
/// for vertical item lists (`UGuiListView` and `UGuiCheckList`).
class UGuiScrollableListBase : public UGuiWidget
{
public:
  explicit UGuiScrollableListBase(const GuiTheme *theme);

  const GuiTheme *GetTheme() const { return Theme; }
  int GetRowHeight() const { return RowHeight; }
  static int ComputeRowHeightForTheme(const GuiTheme *theme);
  void SetVisibleRowCount(int rows);
  void ScrollToEnd();

  void SetBounds(const GuiRect &bounds) override;
  int GetPreferredHeight() const override;
  void UpdateLayout(const GuiRect &parentClientArea) override;
  bool ConsumesScrollDragAt(int x, int y) const override;

  void OnMouseLeave() override;
  bool OnScroll(const GuiScrollEvent &event) override;
  bool ScrollAtPoint(int x, int y, const GuiScrollEvent &event) override;

protected:
  virtual size_t GetItemCount() const = 0;

  int ComputeRowHeight() const;
  int ScrollbarWidthPx() const;
  int TouchSlopPx() const;
  int MinHeight() const;
  void ApplyMinimumBounds();
  int ContentHeight() const;
  int MaxScrollY() const;
  void ClampScroll();
  void EnsureIndexVisible(int index);
  GuiRect ScrollbarTrackRect() const;
  GuiRect ScrollbarThumbRect() const;
  GuiRect ListAreaRect() const;
  void DrawScrollbar(IUGuiRenderer &renderer);
  GuiScrollbarMetrics BuildScrollbarMetrics() const;

  bool HandleScrollbarMouseDown(const GuiMouseEvent &event);
  bool HandleScrollbarMouseMove(const GuiMouseEvent &event);
  bool HandleScrollbarMouseUp();
  void UpdateHoverIndex(int x, int y);
  int RowIndexAtY(int y) const;

  const GuiTheme *Theme;
  int HoverIndex{-1};
  int ScrollOffsetPx{0};
  int RowHeight{20};
  int VisibleRowCount{5};
  bool DragActive{false};
  bool DragMoved{false};
  int DragStartY{0};
  int DragStartScroll{0};
  bool HasLayoutBounds{false};
  GuiRect LayoutBounds{};
  UGuiScrollbarController ScrollbarController;
};

} // namespace cutum

#endif // GUI_SCROLLABLE_LIST_BASE_H
