#pragma once

#include "Gui/Core/GuiScreenBase.h"
#include "Gui/Core/GuiTypes.h"
#include "ResourcePacks/ResourcePackResolver.h"
#include <functional>
#include <memory>

namespace cutum
{

class IUGuiMenuHost;
class UGuiButton;
class UGuiDialogFrame;
class UGuiLabel;
class UGuiPanel;
class UGuiWindow;
class UResourcePackPickerForm;
class UThrowSettingsForm;
class UWorldViewSettingsForm;

class UWorldResourcePacksScreen : public UGuiScreenBase
{
public:
  UWorldResourcePacksScreen(IUGuiMenuHost *host, std::function<void()> onClose);
  ~UWorldResourcePacksScreen();

  void Build(UGuiContext &ctx) override;
  void OnViewportChanged(int width, int height) override;
  void Update(double dt) override;
  bool BlocksGameInput() const override { return true; }

protected:
  void RelayoutOnMetricsChange() override;

private:
  void Relayout();
  void RequestBodyRelayout();
  void SyncApplyButtonState();
  int MeasureViewRulesHeight(const GuiRect &area) const;
  void LayoutViewRules(const GuiRect &area) const;
  int MeasurePacksHeight(const GuiRect &area) const;
  void LayoutPacks(const GuiRect &area) const;
  void OnApply();

  IUGuiMenuHost *Host{nullptr};
  std::function<void()> OnClose;
  UGuiWindow *Window{nullptr};
  UGuiDialogFrame *DialogFrame{nullptr};
  UGuiButton *ApplyBtn{nullptr};
  UGuiLabel *WarningLabel{nullptr};
  std::unique_ptr<UWorldViewSettingsForm> ViewForm;
  std::unique_ptr<UThrowSettingsForm> ThrowForm;
  std::unique_ptr<UResourcePackPickerForm> PackForm;
  bool NeedsBodyRelayout{false};
};

} // namespace cutum
