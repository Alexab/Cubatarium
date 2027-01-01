#include "Gui/Screens/SettingsScreen.h"
#include "App/Settings/AppSettingsSnapshot.h"
#include "App/Settings/UiSettings.h"
#include "Core/Settings/GraphicsQualityProfile.h"
#include "Gui/Core/GuiScale.h"
#include "Gui/Interfaces/IUGuiMenuHost.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiCheckbox.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiSlider.h"
#include "Gui/Widgets/GuiTextInput.h"
#include "Gui/Widgets/ResourcePackPickerForm.h"
#include "Render/Camera/CameraLookSettings.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include <algorithm>
#include <cmath>

namespace cutum
{

const char *USettingsScreen::HudPresetLabel() const
{
  if (SelectedVitalsLayout == HudVitalsLayout::BottomCenter &&
      SelectedVitalsStyle == HudVitalsStyle::Segments)
  {
    return Tr("Segments (Bottom)");
  }
  if (SelectedVitalsLayout == HudVitalsLayout::BottomCenter &&
      SelectedVitalsStyle == HudVitalsStyle::Bars)
  {
    return Tr("Classic (Bottom)");
  }
  if (SelectedVitalsLayout == HudVitalsLayout::TopLeft &&
      SelectedVitalsStyle == HudVitalsStyle::UnitFrame)
  {
    return Tr("Unit Frame");
  }
  if (SelectedVitalsLayout == HudVitalsLayout::BottomDock &&
      SelectedVitalsStyle == HudVitalsStyle::Numeric)
  {
    return Tr("Status Dock");
  }
  if (SelectedVitalsLayout == HudVitalsLayout::TopLeft &&
      SelectedVitalsStyle == HudVitalsStyle::Bars)
  {
    return Tr("Compact (Top-Left)");
  }
  return Tr("Custom");
}

const char *USettingsScreen::VitalsLayoutLabel() const
{
  switch (SelectedVitalsLayout)
  {
  case HudVitalsLayout::TopLeft:
    return Tr("Top-left");
  case HudVitalsLayout::BottomDock:
    return Tr("Bottom dock");
  case HudVitalsLayout::BottomCenter:
  default:
    return Tr("Above hotbar");
  }
}

const char *USettingsScreen::VitalsStyleLabel() const
{
  switch (SelectedVitalsStyle)
  {
  case HudVitalsStyle::Segments:
    return Tr("Segments");
  case HudVitalsStyle::UnitFrame:
    return Tr("Unit frame");
  case HudVitalsStyle::Numeric:
    return Tr("Numeric");
  case HudVitalsStyle::Bars:
  default:
    return Tr("Bars");
  }
}

void USettingsScreen::SyncHudOptionButtons()
{
  if (HudPresetButton)
  {
    HudPresetButton->SetLabel(HudPresetLabel());
  }
  if (VitalsLayoutButton)
  {
    VitalsLayoutButton->SetLabel(VitalsLayoutLabel());
  }
  if (VitalsStyleButton)
  {
    VitalsStyleButton->SetLabel(VitalsStyleLabel());
  }
}

void USettingsScreen::BuildKeyBindings(UGuiPanel &panel, const GuiTheme &theme,
                                       const UiSettings &ui)
{
  auto binding = [&](const char *name, const std::string &value,
                     UGuiLabel *&label, UGuiTextInput *&input)
  {
    auto l = std::make_unique<UGuiLabel>(&theme, name);
    label = l.get();
    panel.AddChild(std::move(l));
    auto v = std::make_unique<UGuiTextInput>(&theme);
    v->SetText(value);
    input = v.get();
    panel.AddChild(std::move(v));
  };
  auto help = std::make_unique<UGuiLabel>(
      &theme, Tr("Keys (letters, punctuation or grave)"));
  help->SetUseSecondaryColor(true);
  BindingHelp = help.get();
  panel.AddChild(std::move(help));
  for (size_t i = 0; i < BindingInputs.size(); ++i)
  {
    const auto &action = PlayerBindings::Bindings[i];
    binding(Tr(action.label), ui.*action.key, BindingLabels[i],
            BindingInputs[i]);
  }
}

void USettingsScreen::BuildGeneralTab(UGuiPanel &general, const GuiTheme &theme,
                                      const AppSettingsSnapshot &appSnap,
                                      UiLanguage lang)
{
  SelectedLanguage = lang;
  auto languageLabel = std::make_unique<UGuiLabel>(&theme, Tr("Language"));
  LanguageLabel = languageLabel.get();
  general.AddChild(std::move(languageLabel));
  auto language = std::make_unique<UGuiButton>(
      &theme,
      SelectedLanguage == UiLanguage::Russian ? Tr("Russian (RU)") : "English");
  LanguageButton = language.get();
  language->SetOnClick(
      [this]()
      {
        SelectedLanguage = SelectedLanguage == UiLanguage::English
                               ? UiLanguage::Russian
                               : UiLanguage::English;
        LanguageButton->SetLabel(SelectedLanguage == UiLanguage::Russian
                                     ? Tr("Russian (RU)")
                                     : "English");
      });
  general.AddChild(std::move(language));

  auto uiScaleLbl = std::make_unique<UGuiLabel>(&theme, Tr("Interface scale:"));
  UiScaleLabel = uiScaleLbl.get();
  general.AddChild(std::move(uiScaleLbl));
  auto uiScaleValue = std::make_unique<UGuiLabel>(
      &theme,
      std::to_string(static_cast<int>(std::lround(UiScaleUser * 100))) + "%");
  uiScaleValue->SetTextAlign(GuiTextAlign::Center);
  UiScaleValueLabel = uiScaleValue.get();
  general.AddChild(std::move(uiScaleValue));
  auto uiScaleSlider = std::make_unique<UGuiSlider>(&theme);
  uiScaleSlider->SetRange(kGuiMinUserScale, kGuiMaxUserScale);
  uiScaleSlider->SetStep(0.05f);
  uiScaleSlider->SetValue(UiScaleUser);
  uiScaleSlider->SetOnValueChanged(
      [this](float value)
      {
        UiScaleUser = value;
        if (UiScaleValueLabel)
        {
          UiScaleValueLabel->SetText(
              std::to_string(static_cast<int>(std::lround(UiScaleUser * 100))) +
              "%");
        }
      });
  uiScaleSlider->SetOnCommit(
      [this](float /*value*/)
      {
        if (Host)
        {
          Host->ApplyLiveUiScale(UiScaleUser);
        }
      });
  UiScaleSlider = uiScaleSlider.get();
  general.AddChild(std::move(uiScaleSlider));

  auto hotbarLbl = std::make_unique<UGuiLabel>(&theme, Tr("Hotbar count:"));
  HotbarCountLabel = hotbarLbl.get();
  general.AddChild(std::move(hotbarLbl));
  auto hotbarMinus = std::make_unique<UGuiButton>(&theme, "-");
  hotbarMinus->SetOnClick(
      [this]()
      {
        HotbarCount = std::max(1, HotbarCount - 1);
        if (HotbarCountValueLabel)
        {
          HotbarCountValueLabel->SetText(std::to_string(HotbarCount));
        }
      });
  HotbarMinusButton = hotbarMinus.get();
  general.AddChild(std::move(hotbarMinus));
  auto hotbarValue =
      std::make_unique<UGuiLabel>(&theme, std::to_string(HotbarCount));
  hotbarValue->SetTextAlign(GuiTextAlign::Center);
  HotbarCountValueLabel = hotbarValue.get();
  general.AddChild(std::move(hotbarValue));
  auto hotbarPlus = std::make_unique<UGuiButton>(&theme, "+");
  hotbarPlus->SetOnClick(
      [this]()
      {
        HotbarCount = std::min(4, HotbarCount + 1);
        if (HotbarCountValueLabel)
        {
          HotbarCountValueLabel->SetText(std::to_string(HotbarCount));
        }
      });
  HotbarPlusButton = hotbarPlus.get();
  general.AddChild(std::move(hotbarPlus));

  auto defaultUserLbl =
      std::make_unique<UGuiLabel>(&theme, Tr("Default user:"));
  DefaultUserLabel = defaultUserLbl.get();
  general.AddChild(std::move(defaultUserLbl));
  auto userIn = std::make_unique<UGuiTextInput>(&theme);
  DefaultUserInput = userIn.get();
  userIn->SetText(appSnap.DefaultUser);
  general.AddChild(std::move(userIn));

  auto defaultWorldLbl =
      std::make_unique<UGuiLabel>(&theme, Tr("Default world folder:"));
  DefaultWorldLabel = defaultWorldLbl.get();
  general.AddChild(std::move(defaultWorldLbl));
  auto worldIn = std::make_unique<UGuiTextInput>(&theme);
  DefaultWorldInput = worldIn.get();
  worldIn->SetText(appSnap.DefaultWorld);
  general.AddChild(std::move(worldIn));

  auto fps = std::make_unique<UGuiCheckbox>(&theme, Tr("Show FPS"));
  ShowFpsBox = fps.get();
  fps->SetChecked(appSnap.Ui.ShowFps);
  general.AddChild(std::move(fps));

  auto perf = std::make_unique<UGuiCheckbox>(&theme, Tr("Show debug overlay"));
  ShowPerformanceBox = perf.get();
  perf->SetChecked(appSnap.Ui.ShowPerformance);
  general.AddChild(std::move(perf));

  auto names =
      std::make_unique<UGuiCheckbox>(&theme, Tr("Show creature names"));
  CreatureNamesBox = names.get();
  names->SetChecked(appSnap.Render.CreatureNameLabels);
  general.AddChild(std::move(names));

  auto hud = std::make_unique<UGuiCheckbox>(&theme, Tr("Legacy HUD"));
  LegacyHudBox = hud.get();
  hud->SetChecked(appSnap.Ui.LegacyHud);
  general.AddChild(std::move(hud));

  auto f1Hint = std::make_unique<UGuiCheckbox>(&theme, Tr("Show F1 help hint"));
  ShowF1HintBox = f1Hint.get();
  f1Hint->SetChecked(appSnap.Ui.ShowF1Hint);
  general.AddChild(std::move(f1Hint));

  auto worldMeta =
      std::make_unique<UGuiCheckbox>(&theme, Tr("Show world name & version"));
  ShowHudWorldMetaBox = worldMeta.get();
  worldMeta->SetChecked(appSnap.Ui.ShowHudWorldMeta);
  general.AddChild(std::move(worldMeta));

  auto presetLbl = std::make_unique<UGuiLabel>(&theme, Tr("HUD preset:"));
  HudPresetLabelWidget = presetLbl.get();
  general.AddChild(std::move(presetLbl));
  auto presetBtn = std::make_unique<UGuiButton>(&theme, HudPresetLabel());
  HudPresetButton = presetBtn.get();
  presetBtn->SetOnClick(
      [this]()
      {
        struct PresetPair
        {
          HudVitalsLayout layout;
          HudVitalsStyle style;
        };
        static constexpr PresetPair kPresets[] = {
            {HudVitalsLayout::BottomCenter, HudVitalsStyle::Segments},
            {HudVitalsLayout::BottomCenter, HudVitalsStyle::Bars},
            {HudVitalsLayout::TopLeft, HudVitalsStyle::UnitFrame},
            {HudVitalsLayout::BottomDock, HudVitalsStyle::Numeric},
            {HudVitalsLayout::TopLeft, HudVitalsStyle::Bars},
        };
        size_t next = 0;
        for (size_t i = 0; i < std::size(kPresets); ++i)
        {
          if (kPresets[i].layout == SelectedVitalsLayout &&
              kPresets[i].style == SelectedVitalsStyle)
          {
            next = (i + 1) % std::size(kPresets);
            break;
          }
        }
        SelectedVitalsLayout = kPresets[next].layout;
        SelectedVitalsStyle = kPresets[next].style;
        SyncHudOptionButtons();
      });
  general.AddChild(std::move(presetBtn));

  auto layoutLbl = std::make_unique<UGuiLabel>(&theme, Tr("Vitals position:"));
  VitalsLayoutLabelWidget = layoutLbl.get();
  general.AddChild(std::move(layoutLbl));
  auto layoutBtn = std::make_unique<UGuiButton>(&theme, VitalsLayoutLabel());
  VitalsLayoutButton = layoutBtn.get();
  layoutBtn->SetOnClick(
      [this]()
      {
        switch (SelectedVitalsLayout)
        {
        case HudVitalsLayout::BottomCenter:
          SelectedVitalsLayout = HudVitalsLayout::TopLeft;
          break;
        case HudVitalsLayout::TopLeft:
          SelectedVitalsLayout = HudVitalsLayout::BottomDock;
          break;
        case HudVitalsLayout::BottomDock:
        default:
          SelectedVitalsLayout = HudVitalsLayout::BottomCenter;
          break;
        }
        SyncHudOptionButtons();
      });
  general.AddChild(std::move(layoutBtn));

  auto styleLbl = std::make_unique<UGuiLabel>(&theme, Tr("Vitals style:"));
  VitalsStyleLabelWidget = styleLbl.get();
  general.AddChild(std::move(styleLbl));
  auto styleBtn = std::make_unique<UGuiButton>(&theme, VitalsStyleLabel());
  VitalsStyleButton = styleBtn.get();
  styleBtn->SetOnClick(
      [this]()
      {
        switch (SelectedVitalsStyle)
        {
        case HudVitalsStyle::Segments:
          SelectedVitalsStyle = HudVitalsStyle::Bars;
          break;
        case HudVitalsStyle::Bars:
          SelectedVitalsStyle = HudVitalsStyle::UnitFrame;
          break;
        case HudVitalsStyle::UnitFrame:
          SelectedVitalsStyle = HudVitalsStyle::Numeric;
          break;
        case HudVitalsStyle::Numeric:
        default:
          SelectedVitalsStyle = HudVitalsStyle::Segments;
          break;
        }
        SyncHudOptionButtons();
      });
  general.AddChild(std::move(styleBtn));
}

void USettingsScreen::BuildGraphicsTab(UGuiPanel &graphics,
                                       const GuiTheme &theme,
                                       const AppSettingsSnapshot &appSnap,
                                       const ProceduralSettings &procSnap)
{
  auto graphicsQualityLbl =
      std::make_unique<UGuiLabel>(&theme, Tr("Graphics quality:"));
  GraphicsQualityLabel = graphicsQualityLbl.get();
  graphics.AddChild(std::move(graphicsQualityLbl));
  auto graphicsQualityBtn = std::make_unique<UGuiButton>(
      &theme, Tr(GraphicsQualityProfile::DisplayName(SelectedGraphicsQuality)));
  graphicsQualityBtn->SetOnClick(
      [this]()
      {
        SelectedGraphicsQuality =
            GraphicsQualityProfile::NextPreset(SelectedGraphicsQuality);
        if (GraphicsQualityButton)
        {
          GraphicsQualityButton->SetLabel(
              Tr(GraphicsQualityProfile::DisplayName(SelectedGraphicsQuality)));
        }
      });
  GraphicsQualityButton = graphicsQualityBtn.get();
  graphics.AddChild(std::move(graphicsQualityBtn));

  auto distance = std::make_unique<UGuiSlider>(&theme);
  distance->SetRange(1.f, 8.f);
  distance->SetStep(1.f);
  distance->SetValue(static_cast<float>(appSnap.RenderDistanceChunks));
  RenderDistSlider = distance.get();
  auto renderDistLbl = std::make_unique<UGuiLabel>(
      &theme, RenderDistanceLabel(distance->GetValue()));
  RenderDistLabel = renderDistLbl.get();
  distance->SetOnValueChanged(
      [this](float value)
      { RenderDistLabel->SetText(RenderDistanceLabel(value)); });
  graphics.AddChild(std::move(renderDistLbl));
  graphics.AddChild(std::move(distance));

  auto lightingLbl = std::make_unique<UGuiLabel>(&theme, Tr("Lighting:"));
  LightingModeLabel = lightingLbl.get();
  graphics.AddChild(std::move(lightingLbl));
  auto lightingBtn = std::make_unique<UGuiButton>(
      &theme,
      Tr(GraphicsQualityProfile::LightingDisplayName(SelectedLightingMode)));
  lightingBtn->SetOnClick(
      [this]()
      {
        SelectedLightingMode =
            GraphicsQualityProfile::NextLightingMode(SelectedLightingMode);
        if (LightingModeButton)
        {
          LightingModeButton->SetLabel(
              Tr(GraphicsQualityProfile::LightingDisplayName(
                  SelectedLightingMode)));
        }
        if (AsyncRelightBox)
        {
          AsyncRelightBox->SetEnabled(SelectedLightingMode ==
                                      LightingMode::Full);
          if (SelectedLightingMode == LightingMode::Flat)
          {
            AsyncRelightBox->SetChecked(false);
          }
        }
      });
  LightingModeButton = lightingBtn.get();
  graphics.AddChild(std::move(lightingBtn));

  auto stream = std::make_unique<UGuiCheckbox>(&theme, Tr("Streaming enabled"));
  StreamingBox = stream.get();
  stream->SetChecked(appSnap.StreamingEnabled);
  graphics.AddChild(std::move(stream));

  auto asyncMesh = std::make_unique<UGuiCheckbox>(&theme, Tr("Async meshing"));
  asyncMesh->SetChecked(appSnap.Render.AsyncMeshing);
  AsyncMeshingBox = asyncMesh.get();
  graphics.AddChild(std::move(asyncMesh));

  auto asyncRelight =
      std::make_unique<UGuiCheckbox>(&theme, Tr("Async relight (Full only)"));
  asyncRelight->SetChecked(procSnap.AsyncRelight &&
                           SelectedLightingMode == LightingMode::Full);
  asyncRelight->SetEnabled(SelectedLightingMode == LightingMode::Full);
  AsyncRelightBox = asyncRelight.get();
  graphics.AddChild(std::move(asyncRelight));

#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  auto androidGpuBox =
      std::make_unique<UGuiCheckbox>(&theme, Tr("GPU render (restart world)"));
  androidGpuBox->SetChecked(SelectedAndroidGpuEnabled);
  androidGpuBox->SetOnChanged([this](bool checked)
                              { SelectedAndroidGpuEnabled = checked; });
  AndroidGpuBox = androidGpuBox.get();
  graphics.AddChild(std::move(androidGpuBox));
#endif
}

void USettingsScreen::BuildAudioTab(UGuiPanel &audioPage, const GuiTheme &theme)
{
  auto audioEnabled =
      std::make_unique<UGuiCheckbox>(&theme, Tr("Enable audio"));
  audioEnabled->SetChecked(AudioTab.Enabled);
  AudioEnabledBox = audioEnabled.get();
  audioPage.AddChild(std::move(audioEnabled));

  auto refreshAudioSliders = [this](bool enabled)
  {
    for (UGuiSlider *slider : AudioSliders)
    {
      if (slider)
      {
        slider->SetEnabled(enabled);
      }
    }
  };
  AudioEnabledBox->SetOnChanged(
      [this, refreshAudioSliders](bool checked)
      {
        AudioTab.Enabled = checked;
        refreshAudioSliders(checked);
        if (Host)
        {
          Host->ApplyLiveAudioSettings(AudioTab);
        }
      });

  auto addVolumeSlider = [&theme, &audioPage, this](const char *labelText,
                                                    int row,
                                                    float AudioSettings::*field)
  {
    auto label = std::make_unique<UGuiLabel>(&theme, labelText);
    AudioRowLabels[row] = label.get();
    audioPage.AddChild(std::move(label));
    auto valueLabel = std::make_unique<UGuiLabel>(
        &theme,
        std::to_string(static_cast<int>(std::lround(AudioTab.*field * 100))) +
            "%");
    valueLabel->SetTextAlign(GuiTextAlign::Center);
    AudioValueLabels[row] = valueLabel.get();
    audioPage.AddChild(std::move(valueLabel));
    auto slider = std::make_unique<UGuiSlider>(&theme);
    slider->SetRange(0.f, 1.f);
    slider->SetStep(0.05f);
    slider->SetValue(AudioTab.*field);
    slider->SetEnabled(AudioTab.Enabled);
    slider->SetOnValueChanged(
        [this, field, row](float value)
        {
          AudioTab.*field = value;
          if (AudioValueLabels[row])
          {
            AudioValueLabels[row]->SetText(
                std::to_string(static_cast<int>(std::lround(value * 100))) +
                "%");
          }
        });
    slider->SetOnCommit(
        [this](float)
        {
          if (Host)
          {
            Host->ApplyLiveAudioSettings(AudioTab);
          }
        });
    AudioSliders[row] = slider.get();
    audioPage.AddChild(std::move(slider));
  };
  addVolumeSlider(Tr("Master volume:"), 0, &AudioSettings::Master);
  addVolumeSlider(Tr("Music volume:"), 1, &AudioSettings::Music);
  addVolumeSlider(Tr("Ambient volume:"), 2, &AudioSettings::Ambient);
  addVolumeSlider(Tr("Effects volume:"), 3, &AudioSettings::Sfx);
  addVolumeSlider(Tr("UI volume:"), 4, &AudioSettings::Ui);
}

void USettingsScreen::BuildControlsTab(UGuiPanel &controls,
                                       const GuiTheme &theme,
                                       const AppSettingsSnapshot &appSnap)
{
  auto controlSchemeLbl =
      std::make_unique<UGuiLabel>(&theme, Tr("Control scheme:"));
  ControlSchemeLabel = controlSchemeLbl.get();
  controls.AddChild(std::move(controlSchemeLbl));
  auto profileBtn = std::make_unique<UGuiButton>(
      &theme, SelectedControlScheme == ControlScheme::Cubatarium
                  ? "Cubatarium"
                  : Tr("Classic"));
  profileBtn->SetOnClick(
      [this]()
      {
        SelectedControlScheme = SelectedControlScheme == ControlScheme::Classic
                                    ? ControlScheme::Cubatarium
                                    : ControlScheme::Classic;
        if (ControlSchemeButton)
        {
          ControlSchemeButton->SetLabel(SelectedControlScheme ==
                                                ControlScheme::Cubatarium
                                            ? "Cubatarium"
                                            : Tr("Classic"));
        }
      });
  ControlSchemeButton = profileBtn.get();
  controls.AddChild(std::move(profileBtn));

  auto addValueSlider =
      [&theme, &controls](const char *labelText, const std::string &valueText,
                          float lo, float hi, float step, float value,
                          UGuiLabel *&label, UGuiLabel *&valueLabel,
                          UGuiSlider *&slider)
  {
    auto l = std::make_unique<UGuiLabel>(&theme, labelText);
    label = l.get();
    controls.AddChild(std::move(l));
    auto v = std::make_unique<UGuiLabel>(&theme, valueText);
    v->SetTextAlign(GuiTextAlign::Center);
    valueLabel = v.get();
    controls.AddChild(std::move(v));
    auto s = std::make_unique<UGuiSlider>(&theme);
    s->SetRange(lo, hi);
    s->SetStep(step);
    s->SetValue(value);
    slider = s.get();
    controls.AddChild(std::move(s));
  };
  auto percent = [](float v)
  { return std::to_string(static_cast<int>(std::lround(v * 100))) + "%"; };
  auto degrees = [this](float v)
  { return std::to_string(static_cast<int>(std::lround(v))) + Tr(" deg"); };
  addValueSlider(Tr("Mouse sensitivity:"), percent(MouseSensitivity),
                 CameraLook::kMinSensitivityScale,
                 CameraLook::kMaxSensitivityScale, 0.05f, MouseSensitivity,
                 SensitivityLabel, SensitivityValueLabel, SensitivitySlider);
  SensitivitySlider->SetOnValueChanged(
      [this, percent](float value)
      {
        MouseSensitivity = value;
        if (SensitivityValueLabel)
        {
          SensitivityValueLabel->SetText(percent(value));
        }
      });
  addValueSlider(Tr("Field of view:"), degrees(FovDegrees),
                 CameraLook::kMinFovDegrees, CameraLook::kMaxFovDegrees, 1.0f,
                 FovDegrees, FovLabel, FovValueLabel, FovSlider);
  FovSlider->SetOnValueChanged(
      [this, degrees](float value)
      {
        FovDegrees = value;
        if (FovValueLabel)
        {
          FovValueLabel->SetText(degrees(value));
        }
      });

  auto invertY = std::make_unique<UGuiCheckbox>(&theme, Tr("Invert mouse Y"));
  invertY->SetChecked(appSnap.Ui.InvertMouseY);
  InvertYBox = invertY.get();
  controls.AddChild(std::move(invertY));

  auto rawMouse = std::make_unique<UGuiCheckbox>(
      &theme, Tr("Raw mouse input (no acceleration)"));
  rawMouse->SetChecked(appSnap.Ui.RawMouseInput);
  RawMouseBox = rawMouse.get();
  controls.AddChild(std::move(rawMouse));

  auto step = std::make_unique<UGuiCheckbox>(&theme, Tr("Step up"));
  StepUpBox = step.get();
  step->SetChecked(appSnap.StepUpEnabled);
  controls.AddChild(std::move(step));

  auto foliage = std::make_unique<UGuiCheckbox>(&theme, Tr("Foliage climb"));
  FoliageClimbBox = foliage.get();
  foliage->SetChecked(appSnap.FoliageClimbEnabled);
  controls.AddChild(std::move(foliage));

  auto fall =
      std::make_unique<UGuiCheckbox>(&theme, Tr("Fall damage in Survival"));
  fall->SetChecked(appSnap.Ui.FallDamage);
  FallDamageBox = fall.get();
  controls.AddChild(std::move(fall));

  auto sneak = std::make_unique<UGuiCheckbox>(
      &theme, Tr("Stay on ledges while crouching in Survival"));
  sneak->SetChecked(appSnap.Ui.SneakEdgeProtection);
  SneakEdgeBox = sneak.get();
  controls.AddChild(std::move(sneak));

  SelectedBotWorldEdits =
      appSnap.BotWorldEdits.empty() ? "role" : appSnap.BotWorldEdits;
  auto botEditText = [this](const std::string &mode) -> std::string
  {
    if (mode == "off")
      return Tr("Off");
    if (mode == "autonomous")
      return Tr("Autonomous");
    return Tr("Role only");
  };
  auto botEditLbl =
      std::make_unique<UGuiLabel>(&theme, Tr("Bot world edits:"));
  BotWorldEditsLabel = botEditLbl.get();
  controls.AddChild(std::move(botEditLbl));
  auto botEditBtn =
      std::make_unique<UGuiButton>(&theme, botEditText(SelectedBotWorldEdits));
  botEditBtn->SetOnClick(
      [this, botEditText]()
      {
        if (SelectedBotWorldEdits == "off")
          SelectedBotWorldEdits = "role";
        else if (SelectedBotWorldEdits == "role")
          SelectedBotWorldEdits = "autonomous";
        else
          SelectedBotWorldEdits = "off";
        if (BotWorldEditsButton)
          BotWorldEditsButton->SetLabel(botEditText(SelectedBotWorldEdits));
      });
  BotWorldEditsButton = botEditBtn.get();
  controls.AddChild(std::move(botEditBtn));

  BuildKeyBindings(controls, theme, appSnap.Ui);
}

void USettingsScreen::BuildPacksTab(UGuiPanel &packs, const GuiTheme &theme,
                                    const AppSettingsSnapshot &appSnap,
                                    UiLanguage lang)
{
  PackForm = std::make_unique<UResourcePackPickerForm>(&theme, lang);
  PackForm->SetPacks(Host ? Host->ListInstalledResourcePacks()
                          : std::vector<InstalledPackInfo>{});
  PackForm->SetSelection(appSnap.DefaultResourcePacks.Primary.empty()
                             ? (Host ? Host->GetDefaultResourcePackSelection()
                                     : ResourcePackSelection{})
                             : appSnap.DefaultResourcePacks);
  PackForm->SetOnLayoutChanged([this]() { NeedsBodyRelayout = true; });
  PackForm->BuildInto(packs);
}

} // namespace cutum
