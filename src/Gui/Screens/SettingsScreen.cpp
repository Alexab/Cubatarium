#include "Gui/Screens/SettingsScreen.h"
#include "App/Settings/AppSettingsSnapshot.h"
#include "App/Settings/GraphicsQualityProfile.h"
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
#include "Gui/Widgets/WorldGenSettingsForm.h"
#include "Render/Camera/CameraLookSettings.h"
#include "ResourcePacks/ResourcePackResolver.h"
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
    label += chunks == 1 ? " chunk" : " chunks";
  return label;
}

void USettingsScreen::OnSave()
{
  if (!Host)
  {
    return;
  }
  if (PackForm && !PackForm->HasValidSelection())
  {
    ShowTab(3);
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
    app.RenderDistanceChunks = static_cast<int>(std::lround(RenderDistSlider->GetValue()));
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
    app.Ui.*PlayerBindings::Bindings[i].key = BindingInputs[i]->GetText();
  if (const char *error = PlayerBindings::Validate(app.Ui))
  {
    BindingHelp->SetText(Tr(error));
    ShowTab(4);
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

  ProceduralSettings proc =
      Host ? Host->LoadProceduralTemplate() : ProceduralSettings{};
  if (WorldForm)
  {
    const ProceduralSettings from_form = WorldForm->ReadSettings();
    proc.Generator = from_form.Generator;
    proc.Seed = from_form.Seed;
  }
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
}

void USettingsScreen::BuildKeyBindings(UGuiPanel &app, const GuiTheme &theme,
                                       const UiSettings &ui)
{
  auto binding = [&](const char *name, const std::string &value,
                     UGuiLabel *&label, UGuiTextInput *&input)
  {
    auto l = std::make_unique<UGuiLabel>(&theme, name);
    label = l.get();
    app.AddChild(std::move(l));
    auto v = std::make_unique<UGuiTextInput>(&theme);
    v->SetText(value);
    input = v.get();
    app.AddChild(std::move(v));
  };
  auto help = std::make_unique<UGuiLabel>(
      &theme, Tr("Keys (letters, punctuation or grave)"));
  BindingHelp = help.get();
  app.AddChild(std::move(help));
  for (size_t i = 0; i < BindingInputs.size(); ++i)
  {
    const auto &action = PlayerBindings::Bindings[i];
    binding(Tr(action.label), ui.*action.key, BindingLabels[i], BindingInputs[i]);
  }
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
  const AppSettingsSnapshot appSnap =
      Host ? Host->LoadAppSettingsSnapshot() : AppSettingsSnapshot{};
  const ProceduralSettings procSnap =
      Host ? Host->LoadProceduralTemplate() : ProceduralSettings{};
  HotbarCount = std::clamp(appSnap.Ui.HotbarCount, 1, 4);
  UiScaleUser =
      std::clamp(appSnap.Ui.UiScaleUser, kGuiMinUserScale, kGuiMaxUserScale);
  SelectedControlScheme = appSnap.Ui.ControlScheme;
  SelectedGraphicsQuality = appSnap.Render.Preset;
  SelectedLightingMode =
      GraphicsQualityProfile::ResolveLightingMode(appSnap.Render);
  SelectedAndroidGpuEnabled = appSnap.Render.AndroidGpuEnabled;
  AudioTab = ClampAudioSettings(appSnap.Audio);
  MouseSensitivity = appSnap.Ui.MouseSensitivity;
  FovDegrees = appSnap.Ui.FovDegrees;

  auto backdrop = std::make_unique<UGuiPanel>(&theme);
  backdrop->SetBounds({0, 0, ViewportW, ViewportH});

  const int winW =
      std::min(theme.DialogDefaultWidth, ViewportW - theme.DialogMargin);
  const int winH =
      std::min(theme.DialogDefaultHeight, ViewportH - theme.DialogMargin);
  auto window = std::make_unique<UGuiWindow>(&theme, Tr("Settings"));
  Window = window.get();
  window->SetBounds(
      {(ViewportW - winW) / 2, (ViewportH - winH) / 2, winW, winH});

  auto frame = std::make_unique<UGuiDialogFrame>(&theme);
  DialogFrame = frame.get();
  frame->SetScrollbarMode(GuiScrollbarMode::Auto);
  frame->CreateTabBar(
      {Tr("Application"), Tr("Audio"), Tr("World defaults"), Tr("Resource packs"), Tr("Controls")},
      [this](int tab) { ShowTab(tab); });

  UGuiPanel &app = frame->AddScrollPage();
  AppPanel = &app;

  SelectedLanguage = ctx.GetLanguage();
  auto languageLabel = std::make_unique<UGuiLabel>(&theme, Tr("Language"));
  LanguageLabel = languageLabel.get();
  app.AddChild(std::move(languageLabel));
  auto language = std::make_unique<UGuiButton>(
      &theme, SelectedLanguage == UiLanguage::Russian ? Tr("Russian (RU)") : "English");
  LanguageButton = language.get();
  language->SetOnClick([this]()
  {
    SelectedLanguage = SelectedLanguage == UiLanguage::English
                           ? UiLanguage::Russian : UiLanguage::English;
    LanguageButton->SetLabel(SelectedLanguage == UiLanguage::Russian
                                 ? Tr("Russian (RU)") : "English");
  });
  app.AddChild(std::move(language));

  auto uiScaleLbl = std::make_unique<UGuiLabel>(&theme, Tr("Interface scale:"));
  UiScaleLabel = uiScaleLbl.get();
  app.AddChild(std::move(uiScaleLbl));
  auto uiScaleValue = std::make_unique<UGuiLabel>(
      &theme,
      std::to_string(static_cast<int>(std::lround(UiScaleUser * 100))) + "%");
  uiScaleValue->SetTextAlign(GuiTextAlign::Center);
  UiScaleValueLabel = uiScaleValue.get();
  app.AddChild(std::move(uiScaleValue));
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
        if (UiScaleSlider)
        {
          UiScaleSlider->SetValue(UiScaleUser);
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
  app.AddChild(std::move(uiScaleSlider));

  auto defaultUserLbl = std::make_unique<UGuiLabel>(&theme, Tr("Default user:"));
  DefaultUserLabel = defaultUserLbl.get();
  app.AddChild(std::move(defaultUserLbl));
  auto userIn = std::make_unique<UGuiTextInput>(&theme);
  DefaultUserInput = userIn.get();
  userIn->SetText(appSnap.DefaultUser);
  app.AddChild(std::move(userIn));
  auto defaultWorldLbl =
      std::make_unique<UGuiLabel>(&theme, Tr("Default world folder:"));
  DefaultWorldLabel = defaultWorldLbl.get();
  app.AddChild(std::move(defaultWorldLbl));
  auto worldIn = std::make_unique<UGuiTextInput>(&theme);
  DefaultWorldInput = worldIn.get();
  worldIn->SetText(appSnap.DefaultWorld);
  app.AddChild(std::move(worldIn));
  auto distance = std::make_unique<UGuiSlider>(&theme);
  distance->SetRange(1.f, 8.f);
  distance->SetStep(1.f);
  distance->SetValue(static_cast<float>(appSnap.RenderDistanceChunks));
  RenderDistSlider = distance.get();
  auto renderDistLbl = std::make_unique<UGuiLabel>(
      &theme, RenderDistanceLabel(distance->GetValue()));
  RenderDistLabel = renderDistLbl.get();
  distance->SetOnValueChanged([this](float value)
                              { RenderDistLabel->SetText(RenderDistanceLabel(value)); });
  app.AddChild(std::move(renderDistLbl));
  app.AddChild(std::move(distance));
  auto stream = std::make_unique<UGuiCheckbox>(&theme, Tr("Streaming enabled"));
  StreamingBox = stream.get();
  stream->SetChecked(appSnap.StreamingEnabled);
  app.AddChild(std::move(stream));
  auto step = std::make_unique<UGuiCheckbox>(&theme, Tr("Step up"));
  StepUpBox = step.get();
  step->SetChecked(appSnap.StepUpEnabled);
  app.AddChild(std::move(step));
  auto foliage = std::make_unique<UGuiCheckbox>(&theme, Tr("Foliage climb"));
  FoliageClimbBox = foliage.get();
  foliage->SetChecked(appSnap.FoliageClimbEnabled);
  app.AddChild(std::move(foliage));
  auto hud = std::make_unique<UGuiCheckbox>(&theme, Tr("Legacy HUD"));
  LegacyHudBox = hud.get();
  hud->SetChecked(appSnap.Ui.LegacyHud);
  app.AddChild(std::move(hud));
  auto perf = std::make_unique<UGuiCheckbox>(&theme, Tr("Show debug overlay"));
  ShowPerformanceBox = perf.get();
  perf->SetChecked(appSnap.Ui.ShowPerformance);
  app.AddChild(std::move(perf));
  auto names = std::make_unique<UGuiCheckbox>(&theme, Tr("Show creature names"));
  CreatureNamesBox = names.get();
  names->SetChecked(appSnap.Render.CreatureNameLabels);
  app.AddChild(std::move(names));
  auto hotbarLbl = std::make_unique<UGuiLabel>(&theme, Tr("Hotbar count:"));
  HotbarCountLabel = hotbarLbl.get();
  app.AddChild(std::move(hotbarLbl));
  auto hotbarValue =
      std::make_unique<UGuiLabel>(&theme, std::to_string(HotbarCount));
  hotbarValue->SetTextAlign(GuiTextAlign::Center);
  HotbarCountValueLabel = hotbarValue.get();
  app.AddChild(std::move(hotbarValue));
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
  app.AddChild(std::move(hotbarMinus));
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
  app.AddChild(std::move(hotbarPlus));

  auto controlSchemeLbl =
      std::make_unique<UGuiLabel>(&theme, Tr("Control scheme:"));
  ControlSchemeLabel = controlSchemeLbl.get();
  app.AddChild(std::move(controlSchemeLbl));
  auto profileBtn = std::make_unique<UGuiButton>(
      &theme, SelectedControlScheme == ControlScheme::Cubatarium ? "Cubatarium"
                                                                 : Tr("Classic"));
  profileBtn->SetOnClick(
      [this]()
      {
        SelectedControlScheme = SelectedControlScheme == ControlScheme::Classic
                                    ? ControlScheme::Cubatarium
                                    : ControlScheme::Classic;
        if (ControlSchemeButton)
        {
          ControlSchemeButton->SetLabel(
              SelectedControlScheme == ControlScheme::Cubatarium ? "Cubatarium"
                                                                 : Tr("Classic"));
        }
      });
  ControlSchemeButton = profileBtn.get();
  app.AddChild(std::move(profileBtn));

  auto graphicsQualityLbl =
      std::make_unique<UGuiLabel>(&theme, Tr("Graphics quality:"));
  GraphicsQualityLabel = graphicsQualityLbl.get();
  app.AddChild(std::move(graphicsQualityLbl));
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
  app.AddChild(std::move(graphicsQualityBtn));

  auto lightingLbl = std::make_unique<UGuiLabel>(&theme, Tr("Lighting:"));
  LightingModeLabel = lightingLbl.get();
  app.AddChild(std::move(lightingLbl));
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
  app.AddChild(std::move(lightingBtn));

  auto asyncMesh = std::make_unique<UGuiCheckbox>(&theme, Tr("Async meshing"));
  asyncMesh->SetChecked(appSnap.Render.AsyncMeshing);
  AsyncMeshingBox = asyncMesh.get();
  app.AddChild(std::move(asyncMesh));

  auto asyncRelight =
      std::make_unique<UGuiCheckbox>(&theme, Tr("Async relight (Full only)"));
  asyncRelight->SetChecked(procSnap.AsyncRelight &&
                           SelectedLightingMode == LightingMode::Full);
  asyncRelight->SetEnabled(SelectedLightingMode == LightingMode::Full);
  AsyncRelightBox = asyncRelight.get();
  app.AddChild(std::move(asyncRelight));

#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  auto androidGpuBox =
      std::make_unique<UGuiCheckbox>(&theme, Tr("GPU render (restart world)"));
  androidGpuBox->SetChecked(SelectedAndroidGpuEnabled);
  androidGpuBox->SetOnChanged([this](bool checked)
                              { SelectedAndroidGpuEnabled = checked; });
  AndroidGpuBox = androidGpuBox.get();
  app.AddChild(std::move(androidGpuBox));
#endif

  UGuiPanel &audioPage = frame->AddScrollPage();
  AudioPanel = &audioPage;

  auto audioEnabled = std::make_unique<UGuiCheckbox>(&theme, Tr("Enable audio"));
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

  UGuiPanel &world = frame->AddScrollPage();
  WorldPanel = &world;
  WorldForm = std::make_unique<UWorldGenSettingsForm>(&theme);
  WorldForm->SetSettings(procSnap);
  WorldForm->BuildInto(world);

  UGuiPanel &packs = frame->AddScrollPage();
  PacksPanel = &packs;
  PackForm = std::make_unique<UResourcePackPickerForm>(&theme);
  PackForm->SetPacks(Host ? Host->ListInstalledResourcePacks()
                          : std::vector<InstalledPackInfo>{});
  PackForm->SetSelection(appSnap.DefaultResourcePacks.Primary.empty()
                             ? (Host ? Host->GetDefaultResourcePackSelection()
                                     : ResourcePackSelection{})
                             : appSnap.DefaultResourcePacks);
  PackForm->BuildInto(packs);

  frame->SetScrollPageLayout(
      0, [this](const GuiRect &area) { return MeasureAppPageHeight(area); },
      [this](const GuiRect &area) { LayoutAppPage(area); });
  frame->SetScrollPageLayout(
      1, [this](const GuiRect &area) { return MeasureAudioPageHeight(area); },
      [this](const GuiRect &area) { LayoutAudioPage(area); });
  frame->SetScrollPageLayout(
      2, [this](const GuiRect &area) { return MeasureWorldPageHeight(area); },
      [this](const GuiRect &area) { LayoutWorldPage(area); });
  frame->SetScrollPageLayout(
      3, [this](const GuiRect &area) { return MeasurePacksPageHeight(area); },
      [this](const GuiRect &area) { LayoutPacksPage(area); });

  UGuiPanel &controls = frame->AddScrollPage();
  ControlsPanel = &controls;
  auto addValueSlider = [&theme, &controls](const char *labelText,
                                            const std::string &valueText,
                                            float lo, float hi, float step,
                                            float value, UGuiLabel *&label,
                                            UGuiLabel *&valueLabel,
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
          SensitivityValueLabel->SetText(percent(value));
      });
  addValueSlider(Tr("Field of view:"), degrees(FovDegrees),
                 CameraLook::kMinFovDegrees, CameraLook::kMaxFovDegrees, 1.0f,
                 FovDegrees, FovLabel, FovValueLabel, FovSlider);
  FovSlider->SetOnValueChanged(
      [this, degrees](float value)
      {
        FovDegrees = value;
        if (FovValueLabel)
          FovValueLabel->SetText(degrees(value));
      });
  auto invertY = std::make_unique<UGuiCheckbox>(&theme, Tr("Invert mouse Y"));
  invertY->SetChecked(appSnap.Ui.InvertMouseY);
  InvertYBox = invertY.get();
  controls.AddChild(std::move(invertY));
  auto rawMouse =
      std::make_unique<UGuiCheckbox>(&theme, Tr("Raw mouse input (no acceleration)"));
  rawMouse->SetChecked(appSnap.Ui.RawMouseInput);
  RawMouseBox = rawMouse.get();
  controls.AddChild(std::move(rawMouse));
  auto fall = std::make_unique<UGuiCheckbox>(&theme, Tr("Fall damage in Survival"));
  fall->SetChecked(appSnap.Ui.FallDamage);
  FallDamageBox = fall.get();
  controls.AddChild(std::move(fall));
  auto sneak = std::make_unique<UGuiCheckbox>(
      &theme, Tr("Stay on ledges while crouching in Survival"));
  sneak->SetChecked(appSnap.Ui.SneakEdgeProtection);
  SneakEdgeBox = sneak.get();
  controls.AddChild(std::move(sneak));
  BuildKeyBindings(controls, theme, appSnap.Ui);
  frame->SetScrollPageLayout(
      4, [this](const GuiRect &area) { return MeasureControlsPageHeight(area); },
      [this](const GuiRect &area) { LayoutControlsPage(area); });

  auto saveBtn = std::make_unique<UGuiButton>(&theme, Tr("Save"));
  saveBtn->SetOnClick([this]() { OnSave(); });
  frame->AddFooterButton(std::move(saveBtn));
  auto cancelBtn = std::make_unique<UGuiButton>(&theme, Tr("Cancel"));
  cancelBtn->SetOnClick(
      [this]()
      {
        if (Host)
        {
          Host->ReturnToMainMenu();
        }
      });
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
  const int winW =
      std::min(theme->DialogDefaultWidth, ViewportW - theme->DialogMargin);
  const int winH =
      std::min(theme->DialogDefaultHeight, ViewportH - theme->DialogMargin);
  Window->SetBounds(
      {(ViewportW - winW) / 2, (ViewportH - winH) / 2, winW, winH});
  DialogFrame->SetBounds(Window->GetClientArea());
  DialogFrame->LayoutFrame();
}

std::vector<GuiGridItem>
USettingsScreen::BuildAppGridItems(const GuiGridSpec &spec) const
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
    items.push_back({label, row, 0, 1, 1, labelH});
    ++row;
    items.push_back({field, row, 0, 1, 1, fieldH});
    ++row;
  };

  auto addCheckPair = [&](UGuiWidget *left, UGuiWidget *right)
  {
    if (cols > 1)
    {
      items.push_back({left, row, 0, 1, 1, checkH});
      items.push_back({right, row, 1, 1, 1, checkH});
      ++row;
      return;
    }
    items.push_back({left, row++, 0, 1, 1, checkH});
    items.push_back({right, row++, 0, 1, 1, checkH});
  };

  items.push_back({UiScaleLabel, row, 0, 1, 1, labelH});
  if (cols > 1)
  {
    items.push_back({UiScaleValueLabel, row, 1, 1, 1, fieldH});
    ++row;
    items.push_back({UiScaleSlider, row, 0, 1, cols, sliderH});
    ++row;
  }
  else
  {
    ++row;
    items.push_back({UiScaleValueLabel, row, 0, 1, 1, fieldH});
    ++row;
    items.push_back({UiScaleSlider, row, 0, 1, 1, sliderH});
    ++row;
  }

  addLabeledField(LanguageLabel, LanguageButton);
  addLabeledField(DefaultUserLabel, DefaultUserInput);
  addLabeledField(DefaultWorldLabel, DefaultWorldInput);
  addLabeledField(RenderDistLabel, RenderDistSlider);
  addCheckPair(StreamingBox, StepUpBox);
  items.push_back({FoliageClimbBox, row, 0, 1, cols, checkH});
  ++row;
  items.push_back({LegacyHudBox, row, 0, 1, cols, checkH});
  ++row;
  items.push_back({ShowPerformanceBox, row, 0, 1, cols, checkH});
  ++row;
  items.push_back({CreatureNamesBox, row, 0, 1, cols, checkH});
  ++row;

  items.push_back({HotbarCountLabel, row, 0, 1, 1, labelH});
  if (cols > 1)
  {
    items.push_back({HotbarCountValueLabel, row, 1, 1, 1, fieldH});
    ++row;
  }
  else
  {
    ++row;
    items.push_back({HotbarCountValueLabel, row, 0, 1, 1, fieldH});
    ++row;
  }
  addLabeledField(ControlSchemeLabel, ControlSchemeButton);
  addLabeledField(GraphicsQualityLabel, GraphicsQualityButton);
  addLabeledField(LightingModeLabel, LightingModeButton);
  addCheckPair(AsyncMeshingBox, AsyncRelightBox);
  if (AndroidGpuBox)
  {
    items.push_back({AndroidGpuBox, row, 0, 1, cols, checkH});
    ++row;
  }
  return items;
}

void USettingsScreen::LayoutHotbarCountControls(const GuiGridSpec &spec) const
{
  if (!HotbarCountValueLabel || !HotbarMinusButton || !HotbarPlusButton)
  {
    return;
  }

  const int btnSize = Scaled(32);
  const int valueW = Scaled(28);
  const int gap = Scaled(6);

  if (spec.columns <= 1)
  {
    const GuiRect anchor = HotbarCountValueLabel->GetBounds();
    const int y = anchor.Y + (anchor.H - btnSize) / 2;
    const int x = anchor.X;
    HotbarCountValueLabel->SetBounds({x, y, valueW, btnSize});
    HotbarPlusButton->SetBounds({x + valueW + gap, y, btnSize, btnSize});
    HotbarMinusButton->SetBounds(
        {x + valueW + gap + btnSize + gap, y, btnSize, btnSize});
    return;
  }

  const GuiRect cell = HotbarCountValueLabel->GetBounds();
  const int y = cell.Y + (cell.H - btnSize) / 2;
  const int startX = cell.X;
  HotbarCountValueLabel->SetBounds({startX, y, valueW, btnSize});
  HotbarPlusButton->SetBounds({startX + valueW + gap, y, btnSize, btnSize});
  HotbarMinusButton->SetBounds(
      {startX + valueW + gap + btnSize + gap, y, btnSize, btnSize});
}

int USettingsScreen::MeasureAppPageHeight(const GuiRect &area) const
{
  const GuiGridSpec spec = BuildTwoColumnSpec(GetMetrics(), area.W);
  return UGuiLayout::GridMeasure(area, spec, BuildAppGridItems(spec));
}

void USettingsScreen::LayoutAppPage(const GuiRect &area) const
{
  const GuiGridSpec spec = BuildTwoColumnSpec(GetMetrics(), area.W);
  UGuiLayout::GridPlace(area, spec, BuildAppGridItems(spec));
  LayoutHotbarCountControls(spec);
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
  items.push_back({AudioEnabledBox, row, 0, 1, cols, checkH});
  ++row;
  for (int i = 0; i < 5; ++i)
  {
    items.push_back({AudioRowLabels[i], row, 0, 1, 1, labelH});
    if (cols > 1)
    {
      items.push_back({AudioValueLabels[i], row, 1, 1, 1, fieldH});
      ++row;
    }
    else
    {
      ++row;
      items.push_back({AudioValueLabels[i], row, 0, 1, 1, fieldH});
      ++row;
    }
    items.push_back({AudioSliders[i], row, 0, 1, cols, sliderH});
    ++row;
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
  auto addSliderRow = [&](UGuiWidget *label, UGuiWidget *value,
                          UGuiWidget *slider)
  {
    items.push_back({label, row, 0, 1, 1, labelH});
    if (cols > 1)
    {
      items.push_back({value, row, 1, 1, 1, fieldH});
      ++row;
    }
    else
    {
      ++row;
      items.push_back({value, row, 0, 1, 1, fieldH});
      ++row;
    }
    items.push_back({slider, row, 0, 1, cols, sliderH});
    ++row;
  };
  addSliderRow(SensitivityLabel, SensitivityValueLabel, SensitivitySlider);
  addSliderRow(FovLabel, FovValueLabel, FovSlider);
  items.push_back({InvertYBox, row, 0, 1, cols, checkH});
  ++row;
  items.push_back({RawMouseBox, row, 0, 1, cols, checkH});
  ++row;
  items.push_back({FallDamageBox, row++, 0, 1, cols, checkH});
  items.push_back({SneakEdgeBox, row++, 0, 1, cols, checkH});
  items.push_back({BindingHelp, row++, 0, 1, cols, labelH});
  for (size_t i = 0; i < BindingInputs.size(); ++i)
  {
    items.push_back({BindingLabels[i], row, 0, 1, 1, labelH});
    if (cols == 1)
      ++row;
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

int USettingsScreen::MeasureWorldPageHeight(const GuiRect &area) const
{
  if (!WorldForm)
  {
    return 0;
  }
  return WorldForm->MeasureGridHeight(area,
                                      BuildTwoColumnSpec(GetMetrics(), area.W));
}

void USettingsScreen::LayoutWorldPage(const GuiRect &area) const
{
  if (!WorldForm)
  {
    return;
  }
  WorldForm->LayoutGrid(area, BuildTwoColumnSpec(GetMetrics(), area.W));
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
