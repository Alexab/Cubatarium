#include "Gui/Screens/PauseScreen.h"
#include "App/Application.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"

namespace cutum
{

template <void (UApplication::*Action)()> struct UPauseScreen::ButtonAction
{
  UApplication *owner;
  void operator()() const { (owner->*Action)(); }
};

UPauseScreen::UPauseScreen(UApplication &application)
    : Application(application)
{
}

void UPauseScreen::Build(UGuiContext &ctx)
{
  const auto *theme = &ctx.GetTheme();
  auto panel = std::make_unique<UGuiPanel>(theme);
  panel->SetDrawBackground(true);
  panel->SetZOrder(50);
  panel->SetVisible(Visible);
  panel->ReserveChildren(4);

  auto title = std::make_unique<UGuiLabel>(theme, Tr("Paused"));
  auto resume = std::make_unique<UGuiButton>(theme, Tr("Resume"));
  resume->SetOnClick(ButtonAction<&UApplication::ResumeFromPause>{&Application});
  auto settings = std::make_unique<UGuiButton>(theme, Tr("Settings"));
  settings->SetOnClick(
      ButtonAction<&UApplication::OpenSettingsFromPause>{&Application});
  auto quit = std::make_unique<UGuiButton>(theme, Tr("Save and Quit to Menu"));
  quit->SetOnClick(ButtonAction<&UApplication::SaveAndQuitFromPause>{&Application});

  Title = static_cast<UGuiLabel *>(panel->AddChild(std::move(title)));
  ResumeBtn = static_cast<UGuiButton *>(panel->AddChild(std::move(resume)));
  SettingsBtn = static_cast<UGuiButton *>(panel->AddChild(std::move(settings)));
  QuitBtn = static_cast<UGuiButton *>(panel->AddChild(std::move(quit)));
  Panel = panel.get();
  Root = std::move(panel);
  Relayout();
}

void UPauseScreen::OnViewportChanged(int width, int height)
{
  UGuiScreenBase::OnViewportChanged(width, height);
  Relayout();
}

void UPauseScreen::OnMetricsChanged(const GuiMetrics &metrics)
{
  UGuiScreenBase::OnMetricsChanged(metrics);
  Relayout();
}

void UPauseScreen::SetVisible(bool visible)
{
  if (visible && Title)
  {
    Title->SetText(Tr("Paused"));
    ResumeBtn->SetLabel(Tr("Resume"));
    SettingsBtn->SetLabel(Tr("Settings"));
    QuitBtn->SetLabel(Tr("Save and Quit to Menu"));
  }
  Visible = visible;
  if (Root)
  {
    Root->SetVisible(visible);
  }
}

void UPauseScreen::Relayout()
{
  if (!Panel)
  {
    return;
  }
  // Sizes follow the GUI scale like the other in-game overlays.
  const int w = Scaled(360);
  const int button_h = Scaled(36);
  const int gap = Scaled(10);
  const int pad = Scaled(24);
  const int title_h = Scaled(32);
  const int h = pad * 2 + title_h + gap + 3 * button_h + 2 * gap;
  const int x = ContentOffsetX + (ViewportW - w) / 2;
  const int y = ContentOffsetY + (ViewportH - h) / 2;
  Panel->SetBounds({x, y, w, h});
  int row = y + pad;
  if (Title)
  {
    Title->SetBounds({x + pad, row, w - 2 * pad, title_h});
  }
  row += title_h + gap;
  for (UGuiButton *button : {ResumeBtn, SettingsBtn, QuitBtn})
  {
    if (button)
    {
      button->SetBounds({x + Scaled(40), row, w - Scaled(80), button_h});
    }
    row += button_h + gap;
  }
}

} // namespace cutum
