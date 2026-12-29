#ifndef GUI_CHECK_LIST_H
#define GUI_CHECK_LIST_H

#include "Gui/Widgets/GuiScrollableListBase.h"
#include <functional>
#include <string>
#include <vector>

namespace cutum
{

struct GuiCheckListItem
{
  std::string Id;
  std::string Label;
  bool Checked{false};
};

class UGuiCheckList : public UGuiScrollableListBase
{
public:
  explicit UGuiCheckList(const GuiTheme *theme);

  void SetItems(std::vector<GuiCheckListItem> items);
  void SetCheckedIds(const std::vector<std::string> &ids);
  std::vector<std::string> GetCheckedIds() const;
  void SetOnChanged(std::function<void()> handler);
  const std::function<void()> &GetOnChanged() const { return OnChanged; }
  bool MoveFocusedItem(int delta);

  bool CanFocus() const override;
  bool Activate() override;
  void RevealFocused();

  void Draw(IUGuiRenderer &renderer) override;
  bool OnMouseDown(const GuiMouseEvent &event) override;
  bool OnMouseUp(const GuiMouseEvent &event) override;
  bool OnMouseMove(const GuiMouseEvent &event) override;
  bool OnKey(const GuiKeyEvent &event) override;

protected:
  size_t GetItemCount() const override { return Items.size(); }

private:
  void EnsureFocusedVisible();
  bool FocusIndex(int index);
  bool ToggleIndex(int index);
  bool HandleKeyNavigation(const GuiKeyEvent &event);
  void NotifyChanged();
  void ApplyCheckedScrollPolicy();

  std::vector<GuiCheckListItem> Items;
  int FocusedIndex{-1};
  std::function<void()> OnChanged;
  bool ReorderDrag{false};
  bool DragStartedInReorderZone{false};
  int PendingToggleIndex{-1};
};

} // namespace cutum

#endif
