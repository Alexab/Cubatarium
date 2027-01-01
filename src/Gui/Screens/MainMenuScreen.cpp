#include "Gui/Screens/MainMenuScreen.h"
#include "Core/Memory/CallbackStorageSource.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Interfaces/IUGuiGameActions.h"
#include "Gui/Layout/GuiLayout.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiWidget.h"
#include "Version.h"
#include <type_traits>
#include <typeinfo>

namespace cutum
{

namespace
{
constexpr int kQuitModalZOrder = 100;
}

UMainMenuScreen::UMainMenuScreen(IUGuiGameActions *actions) : Actions(actions) {}

struct UMainMenuScreen::PrimaryAction
{
  UMainMenuScreen *owner;
  bool resume;
  void operator()() const
  {
    if (auto *actions = owner->Actions)
    {
      if (resume)
        actions->ResumeGame();
      else
        actions->LoadLastWorld();
    }
  }
};

template<void (IUGuiGameActions::*Invoke)()> struct UMainMenuScreen::MenuAction
{
  UMainMenuScreen *owner;
  void operator()() const
  {
    if (auto *actions = owner->Actions)
      (actions->*Invoke)();
  }
};

template<bool Visible> struct UMainMenuScreen::QuitDialogAction
{
  UMainMenuScreen *owner;
  void operator()() const { owner->ShowQuitConfirmation(Visible); }
};

void UMainMenuScreen::ShowQuitConfirmation(bool visible)
{
  QuitDialogVisible = visible;
  if (QuitBackdrop)
  {
    QuitBackdrop->SetVisible(visible);
  }
  if (QuitDialog)
  {
    QuitDialog->SetVisible(visible);
  }
  if (QuitMessage)
  {
    QuitMessage->SetVisible(visible);
  }
  if (QuitYesButton)
  {
    QuitYesButton->SetVisible(visible);
  }
  if (QuitNoButton)
  {
    QuitNoButton->SetVisible(visible);
  }
  if (visible)
  {
    if (QuitBackdrop)
    {
      QuitBackdrop->SetZOrder(kQuitModalZOrder);
    }
    for (UGuiButton *btn : Buttons)
    {
      if (btn)
      {
        btn->SetEnabled(false);
      }
    }
    RelayoutQuitDialog();
  }
  else
  {
    if (QuitBackdrop)
    {
      QuitBackdrop->SetZOrder(0);
    }
    for (UGuiButton *btn : Buttons)
    {
      if (btn)
      {
        btn->SetEnabled(true);
      }
    }
  }
}

void UMainMenuScreen::Build(UGuiContext &ctx)
{
  int w = ctx.GetRenderer().GetWindowWidth();
  int h = ctx.GetRenderer().GetWindowHeight();
  if (w > 0 && h > 0)
  {
    ViewportW = w;
    ViewportH = h;
  }
  const GuiTheme &theme = ctx.GetTheme();
  auto panel = std::make_unique<UGuiPanel>(&theme);
  panel->SetBounds({0, 0, ViewportW, ViewportH});

  auto title = std::make_unique<UGuiLabel>(&theme, "Cubatarium");
  title->SetTextAlign(GuiTextAlign::Center);
  title->SetBounds({0, 0, 400, 56});
  auto *title_label = title.get();

  const bool resume = Actions && Actions->HasPausedSession();
  auto primary = std::make_unique<UGuiButton>(
      &theme, resume ? Tr("Resume") : Tr("Load Last World"));
  primary->SetOnClick(PrimaryAction{this, resume});

  auto loadWorld = std::make_unique<UGuiButton>(&theme, Tr("Load World"));
  loadWorld->SetOnClick(MenuAction<&IUGuiGameActions::OpenLoadWorld>{this});

  std::unique_ptr<UGuiButton> worldSettings;
  if (resume)
  {
    worldSettings = std::make_unique<UGuiButton>(&theme, Tr("World settings"));
    worldSettings->SetOnClick(MenuAction<&IUGuiGameActions::OpenWorldSettings>{this});
  }

  auto newWorld = std::make_unique<UGuiButton>(&theme, Tr("New World"));
  newWorld->SetOnClick(MenuAction<&IUGuiGameActions::OpenNewWorld>{this});

  auto settings = std::make_unique<UGuiButton>(&theme, Tr("Settings"));
  settings->SetOnClick(MenuAction<&IUGuiGameActions::OpenSettings>{this});

  auto quit = std::make_unique<UGuiButton>(&theme, Tr("Quit"));
  quit->SetOnClick(QuitDialogAction<true>{this});

  std::vector<UGuiButton *> buttons;
  buttons.reserve(resume ? 6 : 5);
  buttons.push_back(primary.get());
  if (worldSettings)
  {
    buttons.push_back(worldSettings.get());
  }
  buttons.push_back(loadWorld.get());
  buttons.push_back(newWorld.get());
  buttons.push_back(settings.get());
  buttons.push_back(quit.get());

  auto version = std::make_unique<UGuiLabel>(&theme, kCubatariumVersion);
  version->SetTextAlign(GuiTextAlign::Left);
  version->SetInfoBadgeStyle(true);
  auto *version_label = version.get();

  auto quitBackdrop = std::make_unique<UGuiPanel>(&theme);
  quitBackdrop->SetVisible(false);
  auto *backdrop_panel = quitBackdrop.get();

  auto quitDialog = std::make_unique<UGuiPanel>(&theme);
  quitDialog->SetVisible(false);
  auto *dialog_panel = quitDialog.get();

  auto quitMessage =
      std::make_unique<UGuiLabel>(&theme, Tr("Exit the application?"));
  quitMessage->SetTextAlign(GuiTextAlign::Center);
  quitMessage->SetVisible(false);
  auto *quit_label = quitMessage.get();

  auto quitYes = std::make_unique<UGuiButton>(&theme, Tr("Yes"));
  quitYes->SetVisible(false);
  quitYes->SetOnClick(MenuAction<&IUGuiGameActions::QuitApplication>{this});
  auto *yes_button = quitYes.get();

  auto quitNo = std::make_unique<UGuiButton>(&theme, Tr("No"));
  quitNo->SetVisible(false);
  quitNo->SetOnClick(QuitDialogAction<false>{this});
  auto *no_button = quitNo.get();

  quitDialog->AddChild(std::move(quitMessage));
  quitDialog->AddChild(std::move(quitYes));
  quitDialog->AddChild(std::move(quitNo));
  quitBackdrop->AddChild(std::move(quitDialog));

  panel->AddChild(std::move(title));
  panel->AddChild(std::move(version));
  panel->AddChild(std::move(primary));
  if (worldSettings)
  {
    panel->AddChild(std::move(worldSettings));
  }
  panel->AddChild(std::move(loadWorld));
  panel->AddChild(std::move(newWorld));
  panel->AddChild(std::move(settings));
  panel->AddChild(std::move(quit));
  panel->AddChild(std::move(quitBackdrop));
  Root = std::move(panel);
  Buttons = std::move(buttons);
  Title = title_label;
  VersionLabel = version_label;
  QuitBackdrop = backdrop_panel;
  QuitDialog = dialog_panel;
  QuitMessage = quit_label;
  QuitYesButton = yes_button;
  QuitNoButton = no_button;
  ShowQuitConfirmation(QuitDialogVisible);
  Relayout();
}

MainMenuStorage UMainMenuScreen::InspectOwnedStorage(const UGuiContext &context,
                                                    const IUGuiGameActions *actions) const noexcept
{
  MainMenuStorage out;
  out.present = true;
  if (typeid(*this) != typeid(UMainMenuScreen) || Context != &context || context.GetScreen() != this ||
      !actions || Actions != actions || !Root || typeid(*Root) != typeid(UGuiPanel) ||
      (Buttons.size() != 5 && Buttons.size() != 6))
    return out;

  StlSourceStorage objects, slots, text, callbacks, total;
  const auto *theme = &context.GetTheme();
  const auto node = [&](const auto &child, const auto *owner, bool leaf) {
    using Widget = std::remove_cv_t<std::remove_pointer_t<decltype(owner)>>;
    if (!child || child.get() != owner || typeid(*child) != typeid(Widget) ||
        owner->GetTheme() != theme || (leaf && !child->GetChildren().empty()))
      return false;
    ++out.widgets;
    objects.Add(sizeof(Widget));
    slots.Buffer(child->GetChildren().capacity(), sizeof(std::unique_ptr<UGuiWidget>));
    if constexpr (std::is_same_v<Widget, UGuiLabel>)
      text.Text(owner->GetText());
    else if constexpr (std::is_same_v<Widget, UGuiButton>)
      text.Text(owner->GetLabel());
    return true;
  };
  const auto &children = Root->GetChildren();
  if (children.size() != Buttons.size() + 3 ||
      !node(Root, static_cast<const UGuiPanel *>(Root.get()), false) ||
      !node(children[0], Title, true) || !node(children[1], VersionLabel, true) ||
      !node(children.back(), QuitBackdrop, false))
    return out;
  for (size_t index = 0; index < Buttons.size(); ++index)
    if (!node(children[index + 2], Buttons[index], true) ||
        Buttons[index]->IsEnabled() == QuitDialogVisible)
      return out;
  const auto &backdrop = QuitBackdrop->GetChildren();
  if (backdrop.size() != 1 || !node(backdrop[0], QuitDialog, false))
    return out;
  const auto &dialog = QuitDialog->GetChildren();
  if (dialog.size() != 3 || !node(dialog[0], QuitMessage, true) ||
      !node(dialog[1], QuitYesButton, true) || !node(dialog[2], QuitNoButton, true))
    return out;
  for (const auto *widget : {static_cast<const UGuiWidget *>(QuitBackdrop),
                             static_cast<const UGuiWidget *>(QuitDialog),
                             static_cast<const UGuiWidget *>(QuitMessage),
                             static_cast<const UGuiWidget *>(QuitYesButton),
                             static_cast<const UGuiWidget *>(QuitNoButton)})
    if (widget->IsVisible() != QuitDialogVisible)
      return out;

  out.bindings_match = true;
  out.resume = Buttons.size() == 6;
  out.quit_dialog = QuitDialogVisible;
  const auto callback = [&](auto action, const UGuiButton &button) {
    using Action = decltype(action);
    const auto storage = InspectKnownOwnerCallback<Action>(button.GetOnClick(), this,
                                                            StlSourceStorage::SupportedProfile());
    callbacks.Add(storage.requests);
    out.callbacks += storage.present;
    return storage.supported && storage.present;
  };
  const auto &primary = *Buttons[0];
  const auto *primary_action = primary.GetOnClick().target<PrimaryAction>();
  bool known = callback(PrimaryAction{nullptr, false}, primary) &&
               primary_action && primary_action->resume == out.resume;
  if (out.resume)
    known &= callback(MenuAction<&IUGuiGameActions::OpenWorldSettings>{nullptr}, *Buttons[1]);
  const size_t load = out.resume ? 2 : 1;
  known &= callback(MenuAction<&IUGuiGameActions::OpenLoadWorld>{nullptr}, *Buttons[load]);
  known &= callback(MenuAction<&IUGuiGameActions::OpenNewWorld>{nullptr}, *Buttons[load + 1]);
  known &= callback(MenuAction<&IUGuiGameActions::OpenSettings>{nullptr}, *Buttons[load + 2]);
  known &= callback(QuitDialogAction<true>{nullptr}, *Buttons.back());
  known &= callback(MenuAction<&IUGuiGameActions::QuitApplication>{nullptr}, *QuitYesButton);
  known &= callback(QuitDialogAction<false>{nullptr}, *QuitNoButton);

  StlSourceStorage button_index;
  button_index.Buffer(Buttons.capacity(), sizeof(UGuiButton *));
  out.screen_bytes = sizeof(*this);
  out.widget_bytes = objects.bytes.requested;
  out.children_bytes = slots.bytes.requested;
  out.button_index_bytes = button_index.bytes.requested;
  out.text_bytes = text.bytes.requested;
  out.callback_bytes = callbacks.bytes.requested;
  for (const auto bytes : {out.screen_bytes, out.widget_bytes, out.children_bytes,
                           out.button_index_bytes, out.text_bytes, out.callback_bytes})
    total.Add(bytes);
  out.requested = total.bytes.requested;
  out.supported = known && objects.bytes.supported && slots.bytes.supported &&
                  button_index.bytes.supported && text.bytes.supported && callbacks.bytes.supported &&
                  total.bytes.supported;
  return out;
}

void UMainMenuScreen::OnViewportChanged(int width, int height)
{
  UGuiScreenBase::OnViewportChanged(width, height);
  Relayout();
}

void UMainMenuScreen::RelayoutQuitDialog()
{
  if (!QuitBackdrop || !QuitDialog || !QuitMessage || !QuitYesButton ||
      !QuitNoButton)
  {
    return;
  }
  const GuiTheme *theme = GetMetrics().Theme;
  if (!theme)
  {
    return;
  }
  const int ox = GetContentOffsetX();
  const int oy = GetContentOffsetY();
  QuitBackdrop->SetBounds(
      {0, 0, LastFrameWidth > 0 ? LastFrameWidth : ox + ViewportW,
       LastFrameHeight > 0 ? LastFrameHeight : oy + ViewportH});

  const int margin = theme->DialogMargin;
  const int dialogW = std::min(Scaled(380), std::max(1, ViewportW - margin));
  const int pad = theme->Padding * 2;
  const int msgH = std::max(Scaled(36), QuitMessage->GetPreferredHeight());
  const int btnW = std::min(Scaled(120), std::max(1, (dialogW - pad * 2 - Scaled(16)) / 2));
  const int btnH = std::max(Scaled(36), QuitYesButton->GetPreferredHeight());
  const int btnGap = Scaled(16);
  const int contentH = pad + msgH + Scaled(20) + btnH + pad;
  const int dialogH =
      std::min(std::max(Scaled(150), contentH), std::max(1, ViewportH - margin));
  const int dialogX = ox + (ViewportW - dialogW) / 2;
  const int dialogY = oy + (ViewportH - dialogH) / 2;
  QuitDialog->SetBounds({dialogX, dialogY, dialogW, dialogH});

  const int btnY = dialogY + dialogH - btnH - pad;
  const int clampedMsgH = std::max(0, std::min(msgH, btnY - Scaled(8) - (dialogY + pad)));
  QuitMessage->SetBounds({dialogX + pad, dialogY + pad,
                          std::max(1, dialogW - pad * 2), clampedMsgH});

  const int totalBtnW = btnW * 2 + btnGap;
  const int btnStartX = dialogX + (dialogW - totalBtnW) / 2;
  QuitYesButton->SetBounds({btnStartX, btnY, btnW, btnH});
  QuitNoButton->SetBounds({btnStartX + btnW + btnGap, btnY, btnW, btnH});
}

void UMainMenuScreen::Relayout()
{
  if (!Root)
  {
    return;
  }
  const GuiTheme *theme = GetMetrics().Theme;
  if (!theme)
  {
    return;
  }
  const int ox = GetContentOffsetX();
  const int oy = GetContentOffsetY();
  const GuiRect full{ox, oy, ViewportW, ViewportH};
  Root->SetBounds({0, 0, LastFrameWidth > 0 ? LastFrameWidth : ox + ViewportW,
                   LastFrameHeight > 0 ? LastFrameHeight : oy + ViewportH});

  int bandTop = oy + theme->Padding;
  if (Title)
  {
    const int titleW =
        std::min(Scaled(420), std::max(1, ViewportW - theme->DialogMargin));
    const int titleH = std::max(Scaled(48), Title->GetPreferredHeight());
    Title->SetBounds({0, 0, titleW, titleH});
    UGuiLayout::AnchorChild(full, GuiAnchorKind::TopCenter, Scaled(24), Title);
    const GuiRect tb = Title->GetBounds();
    bandTop = tb.Y + tb.H + theme->Padding;
  }

  int bandBottom = oy + ViewportH - theme->Padding;
  if (VersionLabel)
  {
    const int margin = theme->Padding;
    const int labelH = std::max(theme->FontSizeBody + theme->Padding,
                                VersionLabel->GetPreferredHeight());
    const int labelW = std::max(1, ViewportW - margin * 2);
    const int verY = oy + ViewportH - labelH - margin;
    VersionLabel->SetBounds({ox + margin, verY, labelW, labelH});
    bandBottom = verY - theme->Padding;
  }

  if (!Buttons.empty())
  {
    const int btnW =
        std::min(theme->MenuButtonWidth, std::max(1, ViewportW - theme->DialogMargin));
    const int count = static_cast<int>(Buttons.size());
    int spacing = theme->MenuButtonSpacing;
    int btnH = Buttons.front() ? Buttons.front()->GetPreferredHeight() : Scaled(36);
    const int availH = std::max(count, bandBottom - bandTop);
    int stackH = count * btnH + std::max(0, count - 1) * spacing;
    if (stackH > availH)
    {
      spacing = std::min(spacing, std::max(2, availH / std::max(1, count * 6)));
      btnH = std::max(1, (availH - std::max(0, count - 1) * spacing) / count);
      stackH = count * btnH + std::max(0, count - 1) * spacing;
    }
    const int startX = ox + (ViewportW - btnW) / 2;
    const int centeredY = oy + (ViewportH - stackH) / 2;
    const int clampedY =
        std::clamp(centeredY, bandTop, std::max(bandTop, bandBottom - stackH));
    int y = clampedY;
    for (UGuiButton *btn : Buttons)
    {
      if (btn)
      {
        btn->SetBounds({startX, y, btnW, btnH});
        y += btnH + spacing;
      }
    }
  }

  if (QuitDialogVisible)
  {
    RelayoutQuitDialog();
  }
}

} // namespace cutum
