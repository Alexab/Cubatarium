#ifndef GUI_CHECK_LIST_H
#define GUI_CHECK_LIST_H

#include "Gui/Widgets/GuiWidget.h"
#include "Gui/Core/GuiScrollbarController.h"
#include <functional>
#include <string>
#include <vector>

namespace cutum
{

struct GuiTheme;

struct GuiCheckListItem
{
  std::string Id;
  std::string Label;
  bool Checked{false};
};

class UGuiCheckList : public UGuiWidget
{
public:
  explicit UGuiCheckList(const GuiTheme *theme);

  void SetItems(std::vector<GuiCheckListItem> items);
  void SetCheckedIds(const std::vector<std::string> &ids);
  std::vector<std::string> GetCheckedIds() const;
  void SetOnChanged(std::function<void()> handler);
  const std::function<void()> &GetOnChanged() const { return OnChanged; }
  const GuiTheme *GetTheme() const { return Theme; }
  bool MoveFocusedItem(int delta);
  void SetVisibleRowCount(int rows);

  void SetBounds(const GuiRect &bounds) override;
  int GetPreferredHeight() const override;
  void UpdateLayout(const GuiRect &parentClientArea) override;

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
  bool ConsumesScrollDragAt(int x, int y) const override;

private:
  int ContentHeight() const;
  int MaxScrollY() const;
  void ClampScroll();
  GuiRect ScrollbarTrackRect() const;
  GuiRect ScrollbarThumbRect() const;
  GuiRect ListAreaRect() const;
  void DrawScrollbar(IUGuiRenderer &renderer);
  GuiScrollbarMetrics BuildScrollbarMetrics() const;
  void EnsureFocusedVisible();
  bool FocusIndex(int index);
  bool ToggleIndex(int index);
  bool HandleKeyNavigation(const GuiKeyEvent &event);
  void NotifyChanged();
  void ApplyMinimumBounds();
  void ApplyCheckedScrollPolicy();
  void ScrollToEnd();
  int MinHeight() const;

  const GuiTheme *Theme;
  std::vector<GuiCheckListItem> Items;
  int FocusedIndex{-1};
  int HoverIndex{-1};
  int ScrollOffsetPx{0};
  int RowHeight{20};
  int VisibleRowCount{5};
  std::function<void()> OnChanged;
  bool DragActive{false};
  bool DragMoved{false};
  bool ReorderDrag{false};
  bool DragStartedInReorderZone{false};
  int DragStartY{0};
  int DragStartScroll{0};
  int PendingToggleIndex{-1};
  bool HasLayoutBounds{false};
  GuiRect LayoutBounds{};
  UGuiScrollbarController ScrollbarController;
  int ScrollbarWidthPx() const;
  int TouchSlopPx() const;
};

} // namespace cutum

#endif
