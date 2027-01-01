#pragma once

#include "App/Input/PlayerBindings.h"
#include "Core/Settings/AudioSettings.h"
#include "Core/Settings/RenderSettings.h"
#include "App/Settings/UiSettings.h"
#include "Gui/Core/GuiScreenBase.h"
#include "Gui/Core/GuiTypes.h"
#include "Gui/Layout/GuiLayout.h"
#include <array>
#include <memory>
#include <vector>

namespace cutum
{

class IUGuiMenuHost;
struct AppSettingsSnapshot;
struct ProceduralSettings;
class UGuiButton;
class UGuiCheckbox;
class UGuiDialogFrame;
class UGuiLabel;
class UGuiPanel;
class UGuiSlider;
class UGuiTextInput;
class UGuiWindow;
class UResourcePackPickerForm;

class USettingsScreen : public UGuiScreenBase
{
public:
  explicit USettingsScreen(IUGuiMenuHost *host);
  ~USettingsScreen();

  void Build(UGuiContext &ctx) override;
  void Update(double dt) override;
  void OnViewportChanged(int width, int height) override;
  bool OnCancelRequested() override;

protected:
  void RelayoutOnMetricsChange() override;

private:
  void Relayout();
  void BuildGeneralTab(UGuiPanel &general, const GuiTheme &theme,
                       const AppSettingsSnapshot &appSnap, UiLanguage lang);
  void BuildGraphicsTab(UGuiPanel &graphics, const GuiTheme &theme,
                        const AppSettingsSnapshot &appSnap,
                        const ProceduralSettings &procSnap);
  void BuildAudioTab(UGuiPanel &audioPage, const GuiTheme &theme);
  void BuildControlsTab(UGuiPanel &controls, const GuiTheme &theme,
                        const AppSettingsSnapshot &appSnap);
  void BuildPacksTab(UGuiPanel &packs, const GuiTheme &theme,
                     const AppSettingsSnapshot &appSnap, UiLanguage lang);
  void BuildKeyBindings(UGuiPanel &panel, const GuiTheme &theme,
                        const UiSettings &ui);
  void ShowTab(int tab);
  void OnSave();
  void OnCancel();

  std::vector<GuiGridItem> BuildGeneralGridItems(const GuiGridSpec &spec) const;
  int MeasureGeneralPageHeight(const GuiRect &area) const;
  void LayoutGeneralPage(const GuiRect &area) const;
  void LayoutHotbarCountControls(const GuiGridSpec &spec) const;

  std::vector<GuiGridItem>
  BuildGraphicsGridItems(const GuiGridSpec &spec) const;
  int MeasureGraphicsPageHeight(const GuiRect &area) const;
  void LayoutGraphicsPage(const GuiRect &area) const;

  std::vector<GuiGridItem> BuildAudioGridItems(const GuiGridSpec &spec) const;
  int MeasureAudioPageHeight(const GuiRect &area) const;
  void LayoutAudioPage(const GuiRect &area) const;

  std::vector<GuiGridItem>
  BuildControlsGridItems(const GuiGridSpec &spec) const;
  int MeasureControlsPageHeight(const GuiRect &area) const;
  void LayoutControlsPage(const GuiRect &area) const;

  int MeasurePacksPageHeight(const GuiRect &area) const;
  void LayoutPacksPage(const GuiRect &area) const;

  std::string RenderDistanceLabel(float value) const;
  const char *HudPresetLabel() const;
  const char *VitalsLayoutLabel() const;
  const char *VitalsStyleLabel() const;
  void SyncHudOptionButtons();

  IUGuiMenuHost *Host{nullptr};
  UGuiWindow *Window{nullptr};
  UGuiDialogFrame *DialogFrame{nullptr};
  UGuiPanel *GeneralPanel{nullptr};
  UGuiPanel *GraphicsPanel{nullptr};
  UGuiPanel *AudioPanel{nullptr};
  UGuiPanel *ControlsPanel{nullptr};
  UGuiPanel *PacksPanel{nullptr};

  // General tab.
  UGuiLabel *LanguageLabel{nullptr};
  UGuiButton *LanguageButton{nullptr};
  UiLanguage SelectedLanguage{UiLanguage::English};
  UGuiLabel *UiScaleLabel{nullptr};
  UGuiLabel *UiScaleValueLabel{nullptr};
  UGuiSlider *UiScaleSlider{nullptr};
  UGuiLabel *HotbarCountLabel{nullptr};
  UGuiLabel *HotbarCountValueLabel{nullptr};
  UGuiButton *HotbarMinusButton{nullptr};
  UGuiButton *HotbarPlusButton{nullptr};
  UGuiLabel *DefaultUserLabel{nullptr};
  UGuiTextInput *DefaultUserInput{nullptr};
  UGuiLabel *DefaultWorldLabel{nullptr};
  UGuiTextInput *DefaultWorldInput{nullptr};
  UGuiCheckbox *ShowFpsBox{nullptr};
  UGuiCheckbox *ShowPerformanceBox{nullptr};
  UGuiCheckbox *CreatureNamesBox{nullptr};
  UGuiCheckbox *LegacyHudBox{nullptr};
  UGuiCheckbox *ShowF1HintBox{nullptr};
  UGuiCheckbox *ShowHudWorldMetaBox{nullptr};
  UGuiLabel *HudPresetLabelWidget{nullptr};
  UGuiButton *HudPresetButton{nullptr};
  UGuiLabel *VitalsLayoutLabelWidget{nullptr};
  UGuiButton *VitalsLayoutButton{nullptr};
  UGuiLabel *VitalsStyleLabelWidget{nullptr};
  UGuiButton *VitalsStyleButton{nullptr};
  HudVitalsLayout SelectedVitalsLayout{HudVitalsLayout::BottomCenter};
  HudVitalsStyle SelectedVitalsStyle{HudVitalsStyle::Segments};
  int HotbarCount{1};
  float UiScaleUser{1.f};
  float InitialUiScaleUser{1.f};

  // Graphics tab.
  UGuiLabel *GraphicsQualityLabel{nullptr};
  UGuiButton *GraphicsQualityButton{nullptr};
  PerformancePreset SelectedGraphicsQuality{PerformancePreset::Balanced};
  UGuiLabel *RenderDistLabel{nullptr};
  UGuiSlider *RenderDistSlider{nullptr};
  UGuiLabel *LightingModeLabel{nullptr};
  UGuiButton *LightingModeButton{nullptr};
  LightingMode SelectedLightingMode{LightingMode::Full};
  UGuiCheckbox *StreamingBox{nullptr};
  UGuiCheckbox *AsyncMeshingBox{nullptr};
  UGuiCheckbox *AsyncRelightBox{nullptr};
  UGuiCheckbox *AndroidGpuBox{nullptr};
  bool SelectedAndroidGpuEnabled{true};

  // Audio tab.
  UGuiCheckbox *AudioEnabledBox{nullptr};
  UGuiLabel *AudioRowLabels[5]{};
  UGuiLabel *AudioValueLabels[5]{};
  UGuiSlider *AudioSliders[5]{};
  AudioSettings AudioTab;
  AudioSettings InitialAudio;

  // Controls & Gameplay tab.
  UGuiLabel *ControlSchemeLabel{nullptr};
  UGuiButton *ControlSchemeButton{nullptr};
  ControlScheme SelectedControlScheme{ControlScheme::Classic};
  UGuiLabel *SensitivityLabel{nullptr};
  UGuiLabel *SensitivityValueLabel{nullptr};
  UGuiSlider *SensitivitySlider{nullptr};
  UGuiLabel *FovLabel{nullptr};
  UGuiLabel *FovValueLabel{nullptr};
  UGuiSlider *FovSlider{nullptr};
  UGuiCheckbox *InvertYBox{nullptr};
  UGuiCheckbox *RawMouseBox{nullptr};
  UGuiCheckbox *StepUpBox{nullptr};
  UGuiCheckbox *FoliageClimbBox{nullptr};
  UGuiCheckbox *FallDamageBox{nullptr};
  UGuiCheckbox *SneakEdgeBox{nullptr};
  UGuiLabel *BotWorldEditsLabel{nullptr};
  UGuiButton *BotWorldEditsButton{nullptr};
  std::string SelectedBotWorldEdits{"role"};
  UGuiLabel *BindingHelp{nullptr};
  std::array<UGuiLabel *, PlayerBindings::Bindings.size()> BindingLabels{};
  std::array<UGuiTextInput *, PlayerBindings::Bindings.size()> BindingInputs{};
  float MouseSensitivity{1.f};
  float FovDegrees{90.f};

  // Default resource packs tab.
  std::unique_ptr<UResourcePackPickerForm> PackForm;
  bool NeedsBodyRelayout{false};
};

} // namespace cutum
