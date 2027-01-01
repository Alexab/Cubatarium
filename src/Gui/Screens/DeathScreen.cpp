#include "Gui/Screens/DeathScreen.h"
#include "Core/Memory/CallbackStorageSource.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Interfaces/IUDeathActions.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include <algorithm>
#include <cstdio>
#include <type_traits>
#include <typeinfo>

namespace cutum
{

template<void (IUDeathActions::*Action)()>
struct UDeathScreen::ButtonAction
{
  IUDeathActions *owner;
  void operator()() const { (owner->*Action)(); }
};

UDeathScreen::UDeathScreen(IUDeathActions &actions) : Actions(actions) {}

void UDeathScreen::Build(UGuiContext &ctx)
{
  const auto *theme = &ctx.GetTheme();
  auto panel = std::make_unique<UGuiPanel>(theme);
  panel->SetDrawBackground(true);
  panel->SetZOrder(50);
  panel->SetVisible(Visible);
  panel->ReserveChildren(5);

  auto title = std::make_unique<UGuiLabel>(theme, Hardcore ? Tr("Hardcore World Lost") : Tr("You Died"));
  title->SetTextAlign(GuiTextAlign::Center);
  auto cause = std::make_unique<UGuiLabel>(theme, CauseLabel ? CauseLabel->GetText() : std::string{});
  cause->SetTextAlign(GuiTextAlign::Center);
  cause->SetUseSecondaryColor(true);
  auto respawn = std::make_unique<UGuiButton>(theme, Tr("Respawn"));
  respawn->SetVisible(!Hardcore);
  respawn->SetOnClick(ButtonAction<&IUDeathActions::RespawnPlayerFromDeathScreen>{&Actions});
  auto spectate = std::make_unique<UGuiButton>(theme, Tr("Spectate"));
  spectate->SetOnClick(ButtonAction<&IUDeathActions::SpectateFromDeathScreen>{&Actions});
  auto returnToMenu = std::make_unique<UGuiButton>(theme, Tr("Return to Menu"));
  returnToMenu->SetVisible(Hardcore);
  returnToMenu->SetOnClick(ButtonAction<&IUDeathActions::ScheduleReturnFromDeathScreen>{&Actions});

  auto *nextTitle = static_cast<UGuiLabel *>(panel->AddChild(std::move(title)));
  auto *nextCause = static_cast<UGuiLabel *>(panel->AddChild(std::move(cause)));
  auto *nextRespawn = static_cast<UGuiButton *>(panel->AddChild(std::move(respawn)));
  auto *nextSpectate = static_cast<UGuiButton *>(panel->AddChild(std::move(spectate)));
  auto *nextMenu = static_cast<UGuiButton *>(panel->AddChild(std::move(returnToMenu)));
  Panel = panel.get();
  Root = std::move(panel);
  Title = nextTitle;
  CauseLabel = nextCause;
  RespawnBtn = nextRespawn;
  SpectateBtn = nextSpectate;
  ReturnToMenuBtn = nextMenu;
  Relayout();
}

DeathScreenStorage UDeathScreen::InspectOwnedStorage(const UGuiContext &context,
                                                     const IUDeathActions &actions) const noexcept
{
  DeathScreenStorage out;
  out.present = true;
  out.visible = Visible;
  out.hardcore = Hardcore;
  if (typeid(*this) != typeid(UDeathScreen) || &Actions != &actions ||
      Context != &context || !Root || Root.get() != Panel ||
      typeid(*Root) != typeid(UGuiPanel) || Panel->GetTheme() != &context.GetTheme())
    return out;

  const auto &children = Panel->GetChildren();
  if (children.size() != 5)
    return out;
  const auto *theme = &context.GetTheme();
  const auto matches = [theme](const auto &child, const auto *alias) {
    using Widget = std::remove_cv_t<std::remove_pointer_t<decltype(alias)>>;
    return child && child.get() == alias && typeid(*child) == typeid(Widget) &&
           child->GetChildren().empty() && alias->GetTheme() == theme;
  };
  out.bindings_match = Visible == Panel->IsVisible() &&
      matches(children[0], Title) && matches(children[1], CauseLabel) &&
      matches(children[2], RespawnBtn) && matches(children[3], SpectateBtn) &&
      matches(children[4], ReturnToMenuBtn) &&
      RespawnBtn->IsVisible() == !Hardcore && SpectateBtn->IsVisible() &&
      ReturnToMenuBtn->IsVisible() == Hardcore;
  if (!out.bindings_match)
    return out;

  out.screen_bytes = sizeof(*this);
  out.widgets = 1 + children.size();
  out.widget_bytes = sizeof(UGuiPanel) + 2 * sizeof(UGuiLabel) + 3 * sizeof(UGuiButton);
  StlSourceStorage slots, text, total;
  slots.Buffer(children.capacity(), sizeof(std::unique_ptr<UGuiWidget>));
  for (const auto &child : children)
    slots.Buffer(child->GetChildren().capacity(), sizeof(std::unique_ptr<UGuiWidget>));
  for (const auto *label : {Title, CauseLabel})
    text.Text(label->GetText());
  for (const auto *button : {RespawnBtn, SpectateBtn, ReturnToMenuBtn})
    text.Text(button->GetLabel());

  const bool profile = StlSourceStorage::SupportedProfile();
  const auto respawn = InspectKnownOwnerCallback<ButtonAction<&IUDeathActions::RespawnPlayerFromDeathScreen>>(
      RespawnBtn->GetOnClick(), &actions, profile);
  const auto spectate = InspectKnownOwnerCallback<ButtonAction<&IUDeathActions::SpectateFromDeathScreen>>(
      SpectateBtn->GetOnClick(), &actions, profile);
  const auto menu = InspectKnownOwnerCallback<ButtonAction<&IUDeathActions::ScheduleReturnFromDeathScreen>>(
      ReturnToMenuBtn->GetOnClick(), &actions, profile);
  out.callback_present = {respawn.present, spectate.present, menu.present};
  out.callback_supported = {respawn.supported && respawn.present, spectate.supported && spectate.present,
                            menu.supported && menu.present};
  out.callback_bytes = respawn.requests + spectate.requests + menu.requests;
  out.children_bytes = slots.bytes.requested;
  out.text_bytes = text.bytes.requested;
  for (const auto amount : {out.screen_bytes, out.widget_bytes, out.children_bytes,
                            out.text_bytes, out.callback_bytes})
    total.Add(amount);
  out.requested = total.bytes.requested;
  out.supported = slots.bytes.supported && text.bytes.supported && total.bytes.supported &&
                  out.callback_supported[0] && out.callback_supported[1] && out.callback_supported[2];
  return out;
}

void UDeathScreen::OnViewportChanged(int width, int height)
{
  UGuiScreenBase::OnViewportChanged(width, height);
  Relayout();
}

void UDeathScreen::RelayoutOnMetricsChange()
{
  Relayout();
}

void UDeathScreen::SetVisible(bool visible)
{
  if (visible && Title)
  {
    Title->SetText(Hardcore ? Tr("Hardcore World Lost") : Tr("You Died"));
    RespawnBtn->SetLabel(Tr("Respawn"));
    SpectateBtn->SetLabel(Tr("Spectate"));
    ReturnToMenuBtn->SetLabel(Tr("Return to Menu"));
  }
  Visible = visible;
  if (Root)
  {
    Root->SetVisible(visible);
  }
}

void UDeathScreen::SetHardcore(bool hardcore)
{
  if (Hardcore == hardcore)
    return;
  if (Title)
    Title->SetText(hardcore ? Tr("Hardcore World Lost") : Tr("You Died"));
  Hardcore = hardcore;
  if (RespawnBtn)
  {
    RespawnBtn->SetVisible(!hardcore);
  }
  if (ReturnToMenuBtn)
  {
    ReturnToMenuBtn->SetVisible(hardcore);
  }
  Relayout();
}

void UDeathScreen::SetCause(const std::string &cause)
{
  if (CauseLabel)
  {
    const std::string fallback = Tr("Fatal wounds");
    CauseLabel->SetText(cause.empty() ? fallback
                                      : std::string(Tr(cause.c_str())));
    Relayout();
  }
}

void UDeathScreen::SetCauseWithCoords(const std::string &cause, int x, int y,
                                      int z)
{
  if (CauseLabel)
  {
    const std::string base =
        cause.empty() ? std::string(Tr("Fatal wounds"))
                      : std::string(Tr(cause.c_str()));
    char coords[96];
    std::snprintf(coords, sizeof(coords), "\n%s: X %d  Y %d  Z %d",
                  Tr("Death location"), x, y, z);
    CauseLabel->SetText(base + coords);
    Relayout();
  }
}

void UDeathScreen::Relayout()
{
  if (!Panel)
  {
    return;
  }
  const GuiTheme *theme = Context ? &Context->GetTheme() : nullptr;
  const int pad = theme ? std::max(Scaled(14), theme->Padding * 2) : Scaled(16);
  const int gap = theme ? std::max(Scaled(8), theme->Padding) : Scaled(8);
  const int btnH =
      theme ? std::max(Scaled(32), theme->MenuButtonHeight) : Scaled(36);
  const int titleH =
      theme ? std::max(Scaled(28), theme->TitleBarHeight + theme->Padding)
            : Scaled(32);
  const int causePreferred =
      CauseLabel ? std::max(Scaled(24), CauseLabel->GetPreferredHeight())
                 : Scaled(24);
  const int buttonsH = btnH * 2 + gap;
  const int maxW = std::max(Scaled(220), ViewportW - Scaled(32));
  const int w = std::min(Scaled(390), maxW);
  const int contentH = pad + titleH + gap + causePreferred + pad + buttonsH + pad;
  const int maxH = std::max(Scaled(180), ViewportH - Scaled(32));
  const int h = std::min(contentH, maxH);
  const int x = ContentOffsetX + (ViewportW - w) / 2;
  const int y = ContentOffsetY + (ViewportH - h) / 2;
  Panel->SetBounds({x, y, w, h});

  const int titleY = y + pad;
  if (Title)
  {
    Title->SetBounds({x + pad, titleY, w - pad * 2, titleH});
  }

  const int btnY = y + h - pad - buttonsH;
  const int causeY = titleY + titleH + gap;
  const int causeH = std::max(Scaled(20), std::min(causePreferred, btnY - gap - causeY));
  if (CauseLabel)
  {
    CauseLabel->SetBounds({x + pad, causeY, w - pad * 2, causeH});
  }

  const int btnInset = pad + Scaled(12);
  const int btnX = x + btnInset;
  const int btnW = std::max(Scaled(120), w - btnInset * 2);
  if (RespawnBtn)
  {
    RespawnBtn->SetBounds({btnX, btnY, btnW, btnH});
  }
  if (SpectateBtn)
  {
    SpectateBtn->SetBounds({btnX, Hardcore ? btnY : btnY + btnH + gap, btnW, btnH});
  }
  if (ReturnToMenuBtn)
  {
    ReturnToMenuBtn->SetBounds({btnX, btnY + btnH + gap, btnW, btnH});
  }
}

} // namespace cutum
