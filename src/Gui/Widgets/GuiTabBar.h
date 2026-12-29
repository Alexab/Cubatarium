#ifndef GUI_TAB_BAR_H
#define GUI_TAB_BAR_H

#include "Gui/Widgets/GuiWidget.h"
#include <functional>
#include <string>
#include <vector>

namespace cutum
{

struct GuiTheme;

class UGuiTabBar : public UGuiWidget
{
public:
  UGuiTabBar(const GuiTheme *theme);

  void SetTabs(std::vector<std::string> labels);
  void SetTabs(std::vector<std::string> labels, std::vector<bool> enabled);
  void SetTabEnabled(std::vector<bool> enabled);
  void SetTabEnabled(size_t index, bool enabled);
  int GetActiveTab() const { return ActiveTab; }
  const std::vector<std::string> &GetTabLabels() const { return Labels; }
  const std::vector<bool> &GetEnabledTabs() const { return Enabled; }
  void SetActiveTab(int tab);
  void SetOnTabChanged(std::function<void(int)> handler);
  const GuiTheme *GetTheme() const { return Theme; }
  const std::function<void(int)> &GetOnTabChanged() const
  {
    return OnTabChanged;
  }

  bool CanFocus() const override;
  void Draw(IUGuiRenderer &renderer) override;
  bool OnMouseDown(const GuiMouseEvent &event) override;
  bool OnMouseMove(const GuiMouseEvent &event) override;
  void OnMouseLeave() override;
  bool OnKey(const GuiKeyEvent &event) override;

  int GetPreferredHeight() const override;

private:
  GuiRect TabRect(size_t index) const;
  int TabIndexAt(int x, int y) const;
  bool SelectTab(int index);

  const GuiTheme *Theme;
  std::vector<std::string> Labels;
  std::vector<bool> Enabled;
  int ActiveTab{0};
  int HoverTab{-1};
  std::function<void(int)> OnTabChanged;
};

} // namespace cutum

#endif
