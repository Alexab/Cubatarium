#include "Gui/Screens/SettingsScreen.h"
#include "App/Settings/AppSettingsSnapshot.h"
#include "Core/Settings/GraphicsQualityProfile.h"
#include "App/Settings/UiSettings.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Core/GuiScale.h"
#include "Gui/Interfaces/IUGuiMenuHost.h"
#include "Gui/Layout/GuiLayout.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiCheckbox.h"
#include "Gui/Widgets/GuiDialogFrame.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiSlider.h"
#include "Gui/Widgets/GuiTextInput.h"
#include "Gui/Widgets/GuiWindow.h"
#include "Gui/Widgets/ResourcePackPickerForm.h"
#include "Render/Camera/CameraLookSettings.h"
#include "ResourcePacks/ResourcePackResolver.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include <algorithm>
#include <cmath>

namespace cutum
{

namespace
{

GuiGridSpec BuildTwoColumnSpec(const GuiMetrics &metrics, int width)
{
  GuiGridSpec spec;
  spec.columns = metrics.IsNarrow(width) ? 1 : 2;
  spec.hGap = metrics.Dp(12);
  spec.vGap = metrics.Dp(8);
  spec.Padding = metrics.Dp(4);
  spec.columnWeights = {1, 1};
  return spec;
}

} // namespace

USettingsScreen::USettingsScreen(IUGuiMenuHost *host) : Host(host) {}

USettingsScreen::~USettingsScreen() = default;

std::string USettingsScreen::RenderDistanceLabel(float value) const
{
  const auto chunks = std::lround(value);
  std::string label = Tr("Render distance: ") + std::to_string(chunks);
  if (!Context || Context->GetLanguage() == UiLanguage::English)
  {
    label += chunks == 1 ? " chunk" : " chunks";
  }
  return label;
}

void USettingsScreen::OnCancel()
{
  if (Host)
  {
    Host->ApplyLiveUiScale(InitialUiScaleUser);
    Host->ApplyLiveAudioSettings(InitialAudio);
    Host->ReturnToMainMenu();
  }
}

bool USettingsScreen::OnCancelRequested()
{
  OnCancel();
  return true;
}

void USettingsScreen::OnSave()
{
  if (!Host)
  {
    return;
  }
  if (PackForm && !PackForm->HasValidSelection())
  {
    ShowTab(4);
    return;
  }
  AppSettingsSnapshot app = Host->LoadAppSettingsSnapshot();
  if (DefaultUserInput)
  {
    app.DefaultUser = DefaultUserInput->GetText();
  }
  if (DefaultWorldInput)
  {
    app.DefaultWorld = DefaultWorldInput->GetText();
  }
  if (RenderDistSlider)
  {
    app.RenderDistanceChunks =
        static_cast<int>(std::lround(RenderDistSlider->GetValue()));
  }
  if (StreamingBox)
  {
    app.StreamingEnabled = StreamingBox->IsChecked();
  }
  if (StepUpBox)
  {
    app.StepUpEnabled = StepUpBox->IsChecked();
  }
  if (FoliageClimbBox)
  {
    app.FoliageClimbEnabled = FoliageClimbBox->IsChecked();
  }
  // Changing quality must preserve the config-only diagnostic switches.
  {
    const bool greedy = app.Render.GreedyMeshing;
    const bool face = app.Render.FaceQuads;
    const bool frustum = app.Render.FrustumCulling;
    const bool batch = app.Render.BatchCache;
    const bool android_gpu = SelectedAndroidGpuEnabled;
    const bool async_mesh = AsyncMeshingBox ? AsyncMeshingBox->IsChecked()
                                            : app.Render.AsyncMeshing;
    app.Render = RenderSettings::FromPreset(SelectedGraphicsQuality);
    app.Render.GreedyMeshing = greedy;
    app.Render.FaceQuads = face;
    app.Render.FrustumCulling = frustum;
    app.Render.BatchCache = batch;
    app.Render.AndroidGpuEnabled = android_gpu;
    app.Render.AsyncMeshing = async_mesh;
    app.Render.Lighting = SelectedLightingMode;
    app.Render.LightingModeExplicit = true;
  }
  if (AndroidGpuBox)
  {
    app.Render.AndroidGpuEnabled = AndroidGpuBox->IsChecked();
  }
  if (LegacyHudBox)
  {
    app.Ui.LegacyHud = LegacyHudBox->IsChecked();
  }
  if (ShowPerformanceBox)
  {
    app.Ui.ShowPerformance = ShowPerformanceBox->IsChecked();
  }
  if (CreatureNamesBox)
  {
    app.Render.CreatureNameLabels = CreatureNamesBox->IsChecked();
  }
  for (size_t i = 0; i < BindingInputs.size(); ++i)
  {
    app.Ui.*PlayerBindings::Bindings[i].key = BindingInputs[i]->GetText();
  }
  if (const char *error = PlayerBindings::Validate(app.Ui))
  {
    BindingHelp->SetText(Tr(error));
    ShowTab(3);
    return;
  }
  app.Ui.FallDamage = FallDamageBox->IsChecked();
  app.Ui.SneakEdgeProtection = SneakEdgeBox->IsChecked();
  app.Ui.HotbarCount = std::clamp(HotbarCount, 1, 4);
  app.Ui.UiScaleUser =
      std::clamp(UiScaleUser, kGuiMinUserScale, kGuiMaxUserScale);
  app.Ui.ControlScheme = SelectedControlScheme;
  app.Ui.MouseSensitivity =
      std::clamp(MouseSensitivity, CameraLook::kMinSensitivityScale,
                 CameraLook::kMaxSensitivityScale);
  app.Ui.FovDegrees = std::clamp(FovDegrees, CameraLook::kMinFovDegrees,
                                 CameraLook::kMaxFovDegrees);
  if (InvertYBox)
  {
    app.Ui.InvertMouseY = InvertYBox->IsChecked();
  }
  if (RawMouseBox)
  {
    app.Ui.RawMouseInput = RawMouseBox->IsChecked();
  }
  if (AudioEnabledBox)
  {
    AudioTab.Enabled = AudioEnabledBox->IsChecked();
  }
  app.Audio = ClampAudioSettings(AudioTab);
  if (PackForm)
  {
    app.DefaultResourcePacks = PackForm->ReadSelection();
    if (app.DefaultResourcePacks.WorldgenOwner.empty() &&
        !app.DefaultResourcePacks.Primary.empty())
    {
      app.DefaultResourcePacks.WorldgenOwner =
          app.DefaultResourcePacks.Primary.front();
    }
  }
  if (app.Render.GreedyMeshing && !app.Render.FaceQuads)
  {
    app.Render.FaceQuads = true;
  }

  ProceduralSettings proc = Host->LoadProceduralTemplate();
  if (SelectedLightingMode == LightingMode::Flat)
  {
    proc.AsyncRelight = false;
  }
  else if (AsyncRelightBox)
  {
    proc.AsyncRelight = AsyncRelightBox->IsChecked();
  }
  if (Context && !Context->SetLanguage(SelectedLanguage))
  {
    LanguageButton->SetLabel(Tr("Russian font unavailable"));
    ShowTab(0);
    return;
  }
  app.Ui.Language = SelectedLanguage;
  Host->SaveAppAndTemplateSettings(app, proc);
  Host->ReturnToMainMenu();
}

void USettingsScreen::ShowTab(int tab)
{
  if (DialogFrame)
  {
    DialogFrame->SetActivePage(tab);
  }
  if (Context)
  {
    Context->ClearFocusIfHidden();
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
  PackForm->BuildInto(packs);
}

void USettingsScreen::Build(UGuiContext &ctx)
{
  int w = ctx.GetRenderer().GetWindowWidth();
  int h = ctx.GetRenderer().GetWindowHeight();
  if (w > 0 && h > 0)
  {
    ViewportW = w;
    ViewportH = h;
  }

  const GuiTheme &theme = ctx.GetTheme();
  const UiLanguage lang = ctx.GetLanguage();
  const AppSettingsSnapshot appSnap =
      Host ? Host->LoadAppSettingsSnapshot() : AppSettingsSnapshot{};
  const ProceduralSettings procSnap =
      Host ? Host->LoadProceduralTemplate() : ProceduralSettings{};
  HotbarCount = std::clamp(appSnap.Ui.HotbarCount, 1, 4);
  UiScaleUser =
      std::clamp(appSnap.Ui.UiScaleUser, kGuiMinUserScale, kGuiMaxUserScale);
  InitialUiScaleUser = UiScaleUser;
  SelectedControlScheme = appSnap.Ui.ControlScheme;
  SelectedGraphicsQuality = appSnap.Render.Preset;
  SelectedLightingMode =
      GraphicsQualityProfile::ResolveLightingMode(appSnap.Render);
  SelectedAndroidGpuEnabled = appSnap.Render.AndroidGpuEnabled;
  AudioTab = ClampAudioSettings(appSnap.Audio);
  InitialAudio = AudioTab;
  MouseSensitivity = appSnap.Ui.MouseSensitivity;
  FovDegrees = appSnap.Ui.FovDegrees;

  auto backdrop = std::make_unique<UGuiPanel>(&theme);
  backdrop->SetBounds({0, 0, ViewportW, ViewportH});

  const int winW = std::min(theme.DialogDefaultWidth,
                            std::max(1, ViewportW - theme.DialogMargin));
  const int winH = std::min(theme.DialogDefaultHeight,
                            std::max(1, ViewportH - theme.DialogMargin));
  auto window = std::make_unique<UGuiWindow>(&theme, Tr("Settings"));
  Window = window.get();
  window->SetBounds(
      {(ViewportW - winW) / 2, (ViewportH - winH) / 2, winW, winH});

  auto frame = std::make_unique<UGuiDialogFrame>(&theme);
  DialogFrame = frame.get();
  frame->SetScrollbarMode(GuiScrollbarMode::Auto);
  frame->CreateTabBar({Tr("General"), Tr("Graphics"), Tr("Audio"),
                       Tr("Controls"), Tr("Resource packs")},
                      [this](int /*tab*/)
                      {
                        if (Context)
                        {
                          Context->ClearFocusIfHidden();
                        }
                      });

  GeneralPanel = &frame->AddScrollPage();
  BuildGeneralTab(*GeneralPanel, theme, appSnap, lang);

  GraphicsPanel = &frame->AddScrollPage();
  BuildGraphicsTab(*GraphicsPanel, theme, appSnap, procSnap);

  AudioPanel = &frame->AddScrollPage();
  BuildAudioTab(*AudioPanel, theme);

  ControlsPanel = &frame->AddScrollPage();
  BuildControlsTab(*ControlsPanel, theme, appSnap);

  PacksPanel = &frame->AddScrollPage();
  BuildPacksTab(*PacksPanel, theme, appSnap, lang);

  frame->SetScrollPageLayout(
      0, [this](const GuiRect &area) { return MeasureGeneralPageHeight(area); },
      [this](const GuiRect &area) { LayoutGeneralPage(area); });
  frame->SetScrollPageLayout(
      1,
      [this](const GuiRect &area) { return MeasureGraphicsPageHeight(area); },
      [this](const GuiRect &area) { LayoutGraphicsPage(area); });
  frame->SetScrollPageLayout(
      2, [this](const GuiRect &area) { return MeasureAudioPageHeight(area); },
      [this](const GuiRect &area) { LayoutAudioPage(area); });
  frame->SetScrollPageLayout(
      3,
      [this](const GuiRect &area) { return MeasureControlsPageHeight(area); },
      [this](const GuiRect &area) { LayoutControlsPage(area); });
  frame->SetScrollPageLayout(
      4, [this](const GuiRect &area) { return MeasurePacksPageHeight(area); },
      [this](const GuiRect &area) { LayoutPacksPage(area); });

  auto saveBtn = std::make_unique<UGuiButton>(&theme, Tr("Save"));
  saveBtn->SetOnClick([this]() { OnSave(); });
  frame->AddFooterButton(std::move(saveBtn));
  auto cancelBtn = std::make_unique<UGuiButton>(&theme, Tr("Cancel"));
  cancelBtn->SetOnClick([this]() { OnCancel(); });
  frame->AddFooterButton(std::move(cancelBtn));

  window->AddChild(std::move(frame));
  backdrop->AddChild(std::move(window));
  Root = std::move(backdrop);

  Relayout();
  ShowTab(0);
}

void USettingsScreen::OnViewportChanged(int width, int height)
{
  UGuiScreenBase::OnViewportChanged(width, height);
  Relayout();
}

void USettingsScreen::RelayoutOnMetricsChange()
{
  UGuiScreenBase::RelayoutOnMetricsChange();
  Relayout();
}

void USettingsScreen::Relayout()
{
  if (!Window || !DialogFrame)
  {
    return;
  }
  const GuiTheme *theme = GetMetrics().Theme;
  if (!theme)
  {
    return;
  }
  if (Root)
  {
    Root->SetBounds({0, 0, ViewportW, ViewportH});
  }
  const int winW = std::min(theme->DialogDefaultWidth,
                            std::max(1, ViewportW - theme->DialogMargin));
  const int winH = std::min(theme->DialogDefaultHeight,
                            std::max(1, ViewportH - theme->DialogMargin));
  Window->SetBounds(
      {(ViewportW - winW) / 2, (ViewportH - winH) / 2, winW, winH});
  DialogFrame->SetBounds(Window->GetClientArea());
  DialogFrame->LayoutFrame();
}

std::vector<GuiGridItem>
USettingsScreen::BuildGeneralGridItems(const GuiGridSpec &spec) const
{
  const int cols = std::max(1, spec.columns);
  const int labelH = Scaled(28);
  const int fieldH = Scaled(32);
  const int checkH = Scaled(30);
  const int sliderH = Scaled(28);
  std::vector<GuiGridItem> items;
  int row = 0;

  auto addLabeledField = [&](UGuiWidget *label, UGuiWidget *field)
  {
    if (cols > 1)
    {
      items.push_back({label, row, 0, 1, 1, labelH});
      items.push_back({field, row, 1, 1, 1, fieldH});
      ++row;
      return;
    }
    items.push_back({label, row++, 0, 1, 1, labelH});
    items.push_back({field, row++, 0, 1, 1, fieldH});
  };

  addLabeledField(LanguageLabel, LanguageButton);

  items.push_back({UiScaleLabel, row, 0, 1, 1, labelH});
  if (cols > 1)
  {
    items.push_back({UiScaleValueLabel, row, 1, 1, 1, fieldH});
    ++row;
    items.push_back({UiScaleSlider, row++, 0, 1, cols, sliderH});
  }
  else
  {
    ++row;
    items.push_back({UiScaleValueLabel, row++, 0, 1, 1, fieldH});
    items.push_back({UiScaleSlider, row++, 0, 1, 1, sliderH});
  }

  items.push_back({HotbarCountLabel, row, 0, 1, 1, labelH});
  if (cols > 1)
  {
    items.push_back({HotbarCountValueLabel, row++, 1, 1, 1, fieldH});
  }
  else
  {
    ++row;
    items.push_back({HotbarCountValueLabel, row++, 0, 1, 1, fieldH});
  }

  addLabeledField(DefaultUserLabel, DefaultUserInput);
  addLabeledField(DefaultWorldLabel, DefaultWorldInput);
  items.push_back({ShowPerformanceBox, row++, 0, 1, cols, checkH});
  items.push_back({CreatureNamesBox, row++, 0, 1, cols, checkH});
  items.push_back({LegacyHudBox, row++, 0, 1, cols, checkH});
  return items;
}

void USettingsScreen::LayoutHotbarCountControls(const GuiGridSpec &) const
{
  if (!HotbarCountValueLabel || !HotbarMinusButton || !HotbarPlusButton)
  {
    return;
  }
  const int btnSize = Scaled(32);
  const int valueW = Scaled(32);
  const int gap = Scaled(6);
  const GuiRect cell = HotbarCountValueLabel->GetBounds();
  const int y = cell.Y + (cell.H - btnSize) / 2;
  const int startX = cell.X;
  HotbarMinusButton->SetBounds({startX, y, btnSize, btnSize});
  HotbarCountValueLabel->SetBounds(
      {startX + btnSize + gap, y, valueW, btnSize});
  HotbarPlusButton->SetBounds(
      {startX + btnSize + gap + valueW + gap, y, btnSize, btnSize});
}

int USettingsScreen::MeasureGeneralPageHeight(const GuiRect &area) const
{
  const GuiGridSpec spec = BuildTwoColumnSpec(GetMetrics(), area.W);
  return UGuiLayout::GridMeasure(area, spec, BuildGeneralGridItems(spec));
}

void USettingsScreen::LayoutGeneralPage(const GuiRect &area) const
{
  const GuiGridSpec spec = BuildTwoColumnSpec(GetMetrics(), area.W);
  UGuiLayout::GridPlace(area, spec, BuildGeneralGridItems(spec));
  LayoutHotbarCountControls(spec);
}

std::vector<GuiGridItem>
USettingsScreen::BuildGraphicsGridItems(const GuiGridSpec &spec) const
{
  const int cols = std::max(1, spec.columns);
  const int labelH = Scaled(28);
  const int fieldH = Scaled(32);
  const int checkH = Scaled(30);
  std::vector<GuiGridItem> items;
  int row = 0;

  auto addLabeledField = [&](UGuiWidget *label, UGuiWidget *field)
  {
    if (cols > 1)
    {
      items.push_back({label, row, 0, 1, 1, labelH});
      items.push_back({field, row, 1, 1, 1, fieldH});
      ++row;
      return;
    }
    items.push_back({label, row++, 0, 1, 1, labelH});
    items.push_back({field, row++, 0, 1, 1, fieldH});
  };

  addLabeledField(GraphicsQualityLabel, GraphicsQualityButton);
  addLabeledField(RenderDistLabel, RenderDistSlider);
  addLabeledField(LightingModeLabel, LightingModeButton);
  items.push_back({StreamingBox, row++, 0, 1, cols, checkH});
  if (cols > 1)
  {
    items.push_back({AsyncMeshingBox, row, 0, 1, 1, checkH});
    items.push_back({AsyncRelightBox, row++, 1, 1, 1, checkH});
  }
  else
  {
    items.push_back({AsyncMeshingBox, row++, 0, 1, 1, checkH});
    items.push_back({AsyncRelightBox, row++, 0, 1, 1, checkH});
  }
  if (AndroidGpuBox)
  {
    items.push_back({AndroidGpuBox, row++, 0, 1, cols, checkH});
  }
  return items;
}

int USettingsScreen::MeasureGraphicsPageHeight(const GuiRect &area) const
{
  const GuiGridSpec spec = BuildTwoColumnSpec(GetMetrics(), area.W);
  return UGuiLayout::GridMeasure(area, spec, BuildGraphicsGridItems(spec));
}

void USettingsScreen::LayoutGraphicsPage(const GuiRect &area) const
{
  const GuiGridSpec spec = BuildTwoColumnSpec(GetMetrics(), area.W);
  UGuiLayout::GridPlace(area, spec, BuildGraphicsGridItems(spec));
}

std::vector<GuiGridItem>
USettingsScreen::BuildAudioGridItems(const GuiGridSpec &spec) const
{
  const int cols = std::max(1, spec.columns);
  const int labelH = Scaled(28);
  const int fieldH = Scaled(32);
  const int checkH = Scaled(30);
  const int sliderH = Scaled(28);
  std::vector<GuiGridItem> items;
  int row = 0;
  items.push_back({AudioEnabledBox, row++, 0, 1, cols, checkH});
  for (int i = 0; i < 5; ++i)
  {
    items.push_back({AudioRowLabels[i], row, 0, 1, 1, labelH});
    if (cols > 1)
    {
      items.push_back({AudioValueLabels[i], row++, 1, 1, 1, fieldH});
    }
    else
    {
      ++row;
      items.push_back({AudioValueLabels[i], row++, 0, 1, 1, fieldH});
    }
    items.push_back({AudioSliders[i], row++, 0, 1, cols, sliderH});
  }
  return items;
}

int USettingsScreen::MeasureAudioPageHeight(const GuiRect &area) const
{
  const GuiGridSpec spec = BuildTwoColumnSpec(GetMetrics(), area.W);
  return UGuiLayout::GridMeasure(area, spec, BuildAudioGridItems(spec));
}

void USettingsScreen::LayoutAudioPage(const GuiRect &area) const
{
  const GuiGridSpec spec = BuildTwoColumnSpec(GetMetrics(), area.W);
  UGuiLayout::GridPlace(area, spec, BuildAudioGridItems(spec));
}

std::vector<GuiGridItem>
USettingsScreen::BuildControlsGridItems(const GuiGridSpec &spec) const
{
  const int cols = std::max(1, spec.columns);
  const int labelH = Scaled(28);
  const int fieldH = Scaled(32);
  const int checkH = Scaled(30);
  const int sliderH = Scaled(28);
  std::vector<GuiGridItem> items;
  int row = 0;

  if (cols > 1)
  {
    items.push_back({ControlSchemeLabel, row, 0, 1, 1, labelH});
    items.push_back({ControlSchemeButton, row++, 1, 1, 1, fieldH});
  }
  else
  {
    items.push_back({ControlSchemeLabel, row++, 0, 1, 1, labelH});
    items.push_back({ControlSchemeButton, row++, 0, 1, 1, fieldH});
  }

  auto addSliderRow =
      [&](UGuiWidget *label, UGuiWidget *value, UGuiWidget *slider)
  {
    items.push_back({label, row, 0, 1, 1, labelH});
    if (cols > 1)
    {
      items.push_back({value, row++, 1, 1, 1, fieldH});
    }
    else
    {
      ++row;
      items.push_back({value, row++, 0, 1, 1, fieldH});
    }
    items.push_back({slider, row++, 0, 1, cols, sliderH});
  };
  addSliderRow(SensitivityLabel, SensitivityValueLabel, SensitivitySlider);
  addSliderRow(FovLabel, FovValueLabel, FovSlider);

  auto addCheckPair = [&](UGuiWidget *left, UGuiWidget *right)
  {
    if (cols > 1)
    {
      items.push_back({left, row, 0, 1, 1, checkH});
      items.push_back({right, row++, 1, 1, 1, checkH});
      return;
    }
    items.push_back({left, row++, 0, 1, 1, checkH});
    items.push_back({right, row++, 0, 1, 1, checkH});
  };

  addCheckPair(InvertYBox, RawMouseBox);
  addCheckPair(StepUpBox, FoliageClimbBox);
  items.push_back({FallDamageBox, row++, 0, 1, cols, checkH});
  items.push_back({SneakEdgeBox, row++, 0, 1, cols, checkH});
  items.push_back({BindingHelp, row++, 0, 1, cols, labelH});
  for (size_t i = 0; i < BindingInputs.size(); ++i)
  {
    items.push_back({BindingLabels[i], row, 0, 1, 1, labelH});
    if (cols == 1)
    {
      ++row;
    }
    items.push_back({BindingInputs[i], row++, cols - 1, 1, 1, fieldH});
  }
  return items;
}

int USettingsScreen::MeasureControlsPageHeight(const GuiRect &area) const
{
  const GuiGridSpec spec = BuildTwoColumnSpec(GetMetrics(), area.W);
  return UGuiLayout::GridMeasure(area, spec, BuildControlsGridItems(spec));
}

void USettingsScreen::LayoutControlsPage(const GuiRect &area) const
{
  const GuiGridSpec spec = BuildTwoColumnSpec(GetMetrics(), area.W);
  UGuiLayout::GridPlace(area, spec, BuildControlsGridItems(spec));
}

int USettingsScreen::MeasurePacksPageHeight(const GuiRect &area) const
{
  if (!PackForm)
  {
    return 0;
  }
  return PackForm->MeasureHeight(area);
}

void USettingsScreen::LayoutPacksPage(const GuiRect &area) const
{
  if (!PackForm)
  {
    return;
  }
  PackForm->Layout({area.X, area.Y, area.W, PackForm->MeasureHeight(area)});
}

} // namespace cutum
