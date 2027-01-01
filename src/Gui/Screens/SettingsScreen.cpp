#include "Gui/Screens/SettingsScreen.h"
#include "App/Settings/AppSettingsSnapshot.h"
#include "App/Settings/UiSettings.h"
#include "Core/Settings/GraphicsQualityProfile.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Core/GuiScale.h"
#include "Gui/Interfaces/IUGuiMenuHost.h"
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
#include "WorldGen/Core/ProceduralSettings.h"
#include <algorithm>
#include <cmath>

namespace cutum
{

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
  app.BotWorldEdits = SelectedBotWorldEdits;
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
  if (ShowFpsBox)
  {
    app.Ui.ShowFps = ShowFpsBox->IsChecked();
  }
  if (ShowPerformanceBox)
  {
    app.Ui.ShowPerformance = ShowPerformanceBox->IsChecked();
  }
  if (ShowF1HintBox)
  {
    app.Ui.ShowF1Hint = ShowF1HintBox->IsChecked();
  }
  if (ShowHudWorldMetaBox)
  {
    app.Ui.ShowHudWorldMeta = ShowHudWorldMetaBox->IsChecked();
  }
  app.Ui.VitalsLayout = SelectedVitalsLayout;
  app.Ui.VitalsStyle = SelectedVitalsStyle;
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
  SelectedVitalsLayout = appSnap.Ui.VitalsLayout;
  SelectedVitalsStyle = appSnap.Ui.VitalsStyle;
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
  NeedsBodyRelayout = false;
}

void USettingsScreen::Update(double /*dt*/)
{
  if (NeedsBodyRelayout && DialogFrame)
  {
    NeedsBodyRelayout = false;
    DialogFrame->RelayoutActivePage();
  }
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

} // namespace cutum
