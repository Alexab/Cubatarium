#ifndef GUI_LIST_VIEW_H
#define GUI_LIST_VIEW_H

#include "Gui/Widgets/GuiScrollableListBase.h"
#include <functional>
#include <string>
#include <vector>

namespace cutum
{

class UGuiListView : public UGuiScrollableListBase
{
public:
  explicit UGuiListView(const GuiTheme *theme);

  void SetItems(std::vector<std::string> items);
  // The UI owner keeps the vector object alive, including across its growth.
  void BorrowItems(const std::vector<std::string> &items);
  void BorrowItems(std::vector<std::string> &&) = delete;
  void RefreshItems();
  void SetSelectedIndex(int index);
  int GetSelectedIndex() const { return SelectedIndex; }
  void SetOnSelectionChanged(std::function<void(int)> handler);
  void SetOnItemActivated(std::function<void(int)> handler);
  void SetAcceptKeyNavigation(bool enabled) { AcceptKeyNavigation = enabled; }
  bool GetAcceptKeyNavigation() const { return AcceptKeyNavigation; }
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

  bool CanFocus() const override;
  bool Activate() override;
  void RevealFocused();

  void Draw(IUGuiRenderer &renderer) override;
  bool OnMouseDown(const GuiMouseEvent &event) override;
  bool OnMouseUp(const GuiMouseEvent &event) override;
  bool OnMouseMove(const GuiMouseEvent &event) override;
  bool OnKey(const GuiKeyEvent &event) override;

protected:
  size_t GetItemCount() const override { return CurrentItems().size(); }

private:
  const std::vector<std::string> &CurrentItems() const
  {
    return BorrowedItems ? *BorrowedItems : Items;
  }
  void ApplySelectionScrollPolicy();
  void EnsureSelectedVisible();
  bool SelectIndex(int index);
  bool HandleKeyNavigation(const GuiKeyEvent &event);

  std::vector<std::string> Items;
  const std::vector<std::string> *BorrowedItems{nullptr};
  int SelectedIndex{-1};
  std::function<void(int)> OnSelectionChanged;
  std::function<void(int)> OnItemActivated;
  bool AcceptKeyNavigation{true};
  int PendingSelectIndex{-1};
  bool PendingDoubleClick{false};
};

} // namespace cutum

#endif
