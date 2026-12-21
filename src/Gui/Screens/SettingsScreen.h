#pragma once

#include "App/Settings/AudioSettings.h"
#include "App/Settings/RenderSettings.h"
#include "App/Settings/UiSettings.h"
#include "App/Input/PlayerBindings.h"
#include "Gui/Core/GuiScreenBase.h"
#include "Gui/Core/GuiTypes.h"
#include "Gui/Layout/GuiLayout.h"
#include <memory>
#include <vector>

namespace cutum
{

class IUGuiMenuHost;
class UGuiPanel;
class UGuiWindow;
class UGuiDialogFrame;
class UWorldGenSettingsForm;
class UResourcePackPickerForm;
class UGuiTextInput;
class UGuiCheckbox;
class UGuiLabel;
class UGuiButton;
class UGuiSlider;

class USettingsScreen : public UGuiScreenBase
{
public:
  explicit USettingsScreen(IUGuiMenuHost *host);
  ~USettingsScreen();

  void Build(UGuiContext &ctx) override;
  void OnViewportChanged(int width, int height) override;

private:
  void Relayout();
  void BuildKeyBindings(UGuiPanel &app, const GuiTheme &theme,
                        const UiSettings &ui);
  void ShowTab(int tab);
  void OnSave();
  int MeasureAppPageHeight(const GuiRect &area) const;
  void LayoutAppPage(const GuiRect &area) const;
  void LayoutHotbarCountControls(const GuiGridSpec &spec) const;
  std::vector<GuiGridItem> BuildAppGridItems(const GuiGridSpec &spec) const;
  int MeasureAudioPageHeight(const GuiRect &area) const;
  void LayoutAudioPage(const GuiRect &area) const;
  std::vector<GuiGridItem> BuildAudioGridItems(const GuiGridSpec &spec) const;
  int MeasureWorldPageHeight(const GuiRect &area) const;
  void LayoutWorldPage(const GuiRect &area) const;
  int MeasurePacksPageHeight(const GuiRect &area) const;
  void LayoutPacksPage(const GuiRect &area) const;
  std::vector<GuiGridItem> BuildControlsGridItems(const GuiGridSpec &spec) const;
  int MeasureControlsPageHeight(const GuiRect &area) const;
  void LayoutControlsPage(const GuiRect &area) const;

  IUGuiMenuHost *Host{nullptr};
  UGuiWindow *Window{nullptr};
  UGuiDialogFrame *DialogFrame{nullptr};
  UGuiPanel *AppPanel{nullptr};
  UGuiPanel *AudioPanel{nullptr};
  UGuiPanel *WorldPanel{nullptr};
  UGuiPanel *PacksPanel{nullptr};
  /// Controls tab: look sensitivity, FOV, invert Y, raw mouse.
  UGuiPanel *ControlsPanel{nullptr};
  UGuiLabel *SensitivityLabel{nullptr}, *SensitivityValueLabel{nullptr};
  UGuiSlider *SensitivitySlider{nullptr};
  UGuiLabel *FovLabel{nullptr}, *FovValueLabel{nullptr};
  UGuiSlider *FovSlider{nullptr};
  UGuiCheckbox *InvertYBox{nullptr};
  UGuiCheckbox *RawMouseBox{nullptr};
  UGuiCheckbox *FallDamageBox{nullptr};
  UGuiCheckbox *SneakEdgeBox{nullptr};
  float MouseSensitivity{1.f};
  float FovDegrees{90.f};
  std::unique_ptr<UWorldGenSettingsForm> WorldForm;
  std::unique_ptr<UResourcePackPickerForm> PackForm;

  /// Audio tab rows: [Master, Music, Ambient, Sfx, UI] label / % value /
  /// slider.
  UGuiCheckbox *AudioEnabledBox{nullptr};
  UGuiLabel *AudioRowLabels[5]{};
  UGuiLabel *AudioValueLabels[5]{};
  UGuiSlider *AudioSliders[5]{};
  /// Working copy edited by the Audio tab; committed live on slider commit.
  AudioSettings AudioTab;

  UGuiLabel *DefaultUserLabel{nullptr};
  UGuiLabel *DefaultWorldLabel{nullptr};
  UGuiLabel *RenderDistLabel{nullptr};
  UGuiLabel *BindingHelp{nullptr};
  std::array<UGuiLabel *, PlayerBindings::Bindings.size()> BindingLabels{};
  UGuiLabel *HotbarCountLabel{nullptr};
  UGuiLabel *HotbarCountValueLabel{nullptr};
  UGuiLabel *LanguageLabel{nullptr};
  UGuiButton *LanguageButton{nullptr};
  UiLanguage SelectedLanguage{UiLanguage::English};
  std::string RenderDistanceLabel(float value) const;
  UGuiLabel *UiScaleLabel{nullptr};
  UGuiLabel *UiScaleValueLabel{nullptr};
  UGuiSlider *UiScaleSlider{nullptr};
  UGuiLabel *ControlSchemeLabel{nullptr};
  UGuiButton *ControlSchemeButton{nullptr};
  ControlScheme SelectedControlScheme{ControlScheme::Classic};
  UGuiLabel *GraphicsQualityLabel{nullptr};
  UGuiButton *GraphicsQualityButton{nullptr};
  PerformancePreset SelectedGraphicsQuality{PerformancePreset::Balanced};
  UGuiLabel *LightingModeLabel{nullptr};
  UGuiButton *LightingModeButton{nullptr};
  LightingMode SelectedLightingMode{LightingMode::Full};
  UGuiCheckbox *AsyncMeshingBox{nullptr};
  UGuiCheckbox *AsyncRelightBox{nullptr};
  UGuiCheckbox *AndroidGpuBox{nullptr};
  bool SelectedAndroidGpuEnabled{true};

  UGuiTextInput *DefaultUserInput{nullptr};
  UGuiTextInput *DefaultWorldInput{nullptr};
  UGuiSlider *RenderDistSlider{nullptr};
  UGuiCheckbox *StreamingBox{nullptr};
  UGuiCheckbox *StepUpBox{nullptr};
  UGuiCheckbox *FoliageClimbBox{nullptr};
  UGuiCheckbox *LegacyHudBox{nullptr};
  UGuiCheckbox *ShowPerformanceBox{nullptr};
  UGuiCheckbox *CreatureNamesBox{nullptr};
  std::array<UGuiTextInput *, PlayerBindings::Bindings.size()> BindingInputs{};
  UGuiButton *HotbarMinusButton{nullptr};
  UGuiButton *HotbarPlusButton{nullptr};
  int HotbarCount{1};
  float UiScaleUser{1.f};
};

} // namespace cutum
