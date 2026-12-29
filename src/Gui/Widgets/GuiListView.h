#ifndef GUI_LIST_VIEW_H
#define GUI_LIST_VIEW_H

#include "Gui/Core/GuiScrollbarController.h"
#include "Gui/Widgets/GuiWidget.h"
#include <functional>
#include <string>
#include <vector>

namespace cutum
{

struct GuiTheme;

class UGuiListView : public UGuiWidget
{
public:
  UGuiListView(const GuiTheme *theme);

  void SetItems(std::vector<std::string> items);
  // The UI owner keeps the vector object alive, including across its growth.
  void BorrowItems(const std::vector<std::string> &items);
  void BorrowItems(std::vector<std::string> &&) = delete;
  void RefreshItems();
  void SetSelectedIndex(int index);
  int GetSelectedIndex() const { return SelectedIndex; }
  int GetRowHeight() const { return RowHeight; }
  void SetOnSelectionChanged(std::function<void(int)> handler);
  void SetOnItemActivated(std::function<void(int)> handler);
  void SetAcceptKeyNavigation(bool enabled) { AcceptKeyNavigation = enabled; }
  bool GetAcceptKeyNavigation() const { return AcceptKeyNavigation; }
  const GuiTheme *GetTheme() const { return Theme; }
  const std::vector<std::string> &GetOwnedItems() const { return Items; }
  const std::vector<std::string> *GetBorrowedItems() const
  {
    return BorrowedItems;
  }
  const std::function<void(int)> &GetOnSelectionChanged() const
  {
    return OnSelectionChanged;
  }
  const std::function<void(int)> &GetOnItemActivated() const
  {
    return OnItemActivated;
  }
  void SetVisibleRowCount(int rows);
  void ScrollToEnd();

  void SetBounds(const GuiRect &bounds) override;
  int GetPreferredHeight() const override;
  void UpdateLayout(const GuiRect &parentClientArea) override;
  bool ConsumesScrollDragAt(int x, int y) const override;

  bool CanFocus() const override;
  bool Activate() override;
  void RevealFocused();

  void Draw(IUGuiRenderer &renderer) override;
  bool OnMouseDown(const GuiMouseEvent &event) override;
  bool OnMouseUp(const GuiMouseEvent &event) override;
  bool OnMouseMove(const GuiMouseEvent &event) override;
  void OnMouseLeave() override;
  bool OnKey(const GuiKeyEvent &event) override;
  bool OnScroll(const GuiScrollEvent &event) override;
  bool ScrollAtPoint(int x, int y, const GuiScrollEvent &event) override;

private:
  const std::vector<std::string> &CurrentItems() const
  {
    return BorrowedItems ? *BorrowedItems : Items;
  }
  int ContentHeight() const;
  int MaxScrollY() const;
  int MinHeight() const;
  void ClampScroll();
  void ApplyMinimumBounds();
  void ApplySelectionScrollPolicy();
  GuiRect ScrollbarTrackRect() const;
  GuiRect ScrollbarThumbRect() const;
  GuiRect ListAreaRect() const;
  void DrawScrollbar(IUGuiRenderer &renderer);
  GuiScrollbarMetrics BuildScrollbarMetrics() const;
  void EnsureSelectedVisible();
  bool SelectIndex(int index);
  bool HandleKeyNavigation(const GuiKeyEvent &event);

  const GuiTheme *Theme;
  std::vector<std::string> Items;
  const std::vector<std::string> *BorrowedItems{nullptr};
  int SelectedIndex{-1};
  int HoverIndex{-1};
  int ScrollOffsetPx{0};
  int RowHeight{20};
  int VisibleRowCount{5};
  std::function<void(int)> OnSelectionChanged;
  std::function<void(int)> OnItemActivated;
  bool AcceptKeyNavigation{true};
  bool DragActive{false};
  bool DragMoved{false};
  int DragStartY{0};
  int DragStartScroll{0};
  int PendingSelectIndex{-1};
  bool PendingDoubleClick{false};
  bool HasLayoutBounds{false};
  GuiRect LayoutBounds{};
  UGuiScrollbarController ScrollbarController;
  int ScrollbarWidthPx() const;
  int TouchSlopPx() const;
};

} // namespace cutum

#endif
