#pragma once

#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "Gui/Core/GuiScreenBase.h"
#include "Gui/Core/GuiTypes.h"
#include <memory>

namespace cutum
{

class IUGuiMenuHost;
class UGuiButton;
class UGuiCheckbox;
class UGuiDialogFrame;
class UGuiLabel;
class UGuiListView;
class UGuiPanel;
class UGuiWindow;
class UResourcePackPickerForm;
class UWorldGenSettingsForm;
class UWorldViewSettingsForm;

class UNewWorldScreen : public UGuiScreenBase
{
public:
  explicit UNewWorldScreen(IUGuiMenuHost *host);
  ~UNewWorldScreen();

  void Build(UGuiContext &ctx) override;
  bool InspectCallbacks(const UGuiContext &ctx, const IUGuiMenuHost *expected,
                        size_t &count, size_t &bytes) const noexcept;
  void Update(double dt) override;
  void OnViewportChanged(int width, int height) override;

protected:
  void RelayoutOnMetricsChange() override;

private:
  void Relayout();
  void RequestBodyRelayout();
  void OnCreate();
  void OnGameModeChanged(int index);
  void OnTabSwitched(int tab);
  void SyncPackValidationState();

  int MeasureGeneralPageHeight(const GuiRect &area) const;
  void LayoutGeneralPage(const GuiRect &area) const;
  int MeasureWorldgenPageHeight(const GuiRect &area) const;
  void LayoutWorldgenPage(const GuiRect &area) const;
  int MeasureViewPacksPageHeight(const GuiRect &area) const;
  void LayoutViewPacksPage(const GuiRect &area) const;

  WorldGameMode ReadSelectedGameMode() const;
  WorldDifficulty ReadSelectedDifficulty() const;

  IUGuiMenuHost *Host{nullptr};
  UGuiWindow *Window{nullptr};
  UGuiDialogFrame *DialogFrame{nullptr};
  UGuiPanel *GeneralPage{nullptr};
  UGuiPanel *WorldgenPage{nullptr};
  UGuiPanel *ViewPacksPage{nullptr};
  UGuiPanel *ViewPanel{nullptr};
  UGuiPanel *PackPanel{nullptr};
  UGuiButton *CreateBtn{nullptr};

  UGuiLabel *GameModeSectionLabel{nullptr};
  UGuiListView *GameModeList{nullptr};
  UGuiLabel *GameModeDescLabel{nullptr};
  UGuiLabel *DifficultySectionLabel{nullptr};
  UGuiListView *DifficultyList{nullptr};
  UGuiCheckbox *AllowCheatsCheckbox{nullptr};
  UGuiLabel *PackErrorLabel{nullptr};

  std::unique_ptr<UWorldGenSettingsForm> WorldForm;
  UGuiLabel *ViewSectionLabel{nullptr};
  std::unique_ptr<UWorldViewSettingsForm> ViewForm;
  UGuiLabel *PackSectionLabel{nullptr};
  std::unique_ptr<UResourcePackPickerForm> PackForm;
  bool NeedsBodyRelayout{false};
};

} // namespace cutum
