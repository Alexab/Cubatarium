#include "Gui/Screens/WorldResourcePacksScreen.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiMetrics.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Interfaces/IUGuiMenuHost.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiDialogFrame.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiWindow.h"
#include "Gui/Widgets/ResourcePackPickerForm.h"
#include "Gui/Widgets/ThrowSettingsForm.h"
#include "Gui/Widgets/WorldViewSettingsForm.h"
#include <algorithm>

namespace cutum
{

UWorldResourcePacksScreen::UWorldResourcePacksScreen(
    IUGuiMenuHost *host, std::function<void()> onClose)
    : Host(host), OnClose(std::move(onClose))
{
}

UWorldResourcePacksScreen::~UWorldResourcePacksScreen() = default;

void UWorldResourcePacksScreen::OnApply()
{
  if (!Host || !PackForm)
  {
    return;
  }
  if (!PackForm->HasValidSelection())
  {
    SyncApplyButtonState();
    if (DialogFrame)
    {
      DialogFrame->SetActivePage(1);
    }
    return;
  }
  ResourcePackSelection selection = PackForm->ReadSelection();
  if (selection.Primary.empty())
  {
    return;
  }
  if (selection.WorldgenOwner.empty())
  {
    selection.WorldgenOwner = selection.Primary.front();
  }
  const WorldViewSettings view =
      ViewForm ? ViewForm->ReadSettings() : WorldViewSettings{};
  if (!Host->ApplyWorldSettings(selection, view))
  {
    return;
  }
  if (ThrowForm && !Host->ApplyThrowSettings(ThrowForm->ReadSettings()))
  {
    return;
  }
  if (OnClose)
  {
    OnClose();
  }
}

void UWorldResourcePacksScreen::Build(UGuiContext &ctx)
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
  auto backdrop = std::make_unique<UGuiPanel>(&theme);
  backdrop->SetBounds({0, 0, ViewportW, ViewportH});

  const int winW = std::min(theme.DialogResourcePacksWidth,
                            std::max(1, ViewportW - theme.DialogMargin));
  const int winH = std::min(theme.DialogResourcePacksHeight,
                            std::max(1, ViewportH - theme.DialogMargin));
  auto window = std::make_unique<UGuiWindow>(&theme, Tr("World settings"));
  Window = window.get();
  window->SetBounds(
      {(ViewportW - winW) / 2, (ViewportH - winH) / 2, winW, winH});

  auto frame = std::make_unique<UGuiDialogFrame>(&theme);
  DialogFrame = frame.get();
  frame->SetScrollbarMode(GuiScrollbarMode::Auto);
  frame->CreateTabBar({Tr("View & Rules"), Tr("Resource packs")},
                      [this](int /*tab*/)
                      {
                        if (Context)
                        {
                          Context->ClearFocusIfHidden();
                        }
                      });

  // ---- Tab 0: View & Gameplay rules ------------------------------------
  UGuiPanel &viewRulesPage = frame->AddScrollPage();
  ViewForm = std::make_unique<UWorldViewSettingsForm>(&theme, lang);
  ViewForm->SetSettings(Host ? Host->GetCurrentWorldViewSettings()
                             : WorldViewSettings{});
  ViewForm->SetOnLayoutChanged([this]() { RequestBodyRelayout(); });
  ViewForm->BuildInto(viewRulesPage);

  ThrowForm = std::make_unique<UThrowSettingsForm>(
      &theme, Host ? Host->GetCurrentThrowSettings() : ThrowSettings{}, lang);
  ThrowForm->SetOnLayoutChanged([this]() { RequestBodyRelayout(); });
  ThrowForm->BuildInto(viewRulesPage);

  // ---- Tab 1: Resource packs -------------------------------------------
  UGuiPanel &packsPage = frame->AddScrollPage();
  auto warn = std::make_unique<UGuiLabel>(
      &theme, Tr("Changing packs may alter block textures."));
  warn->SetUseSecondaryColor(true);
  WarningLabel = warn.get();
  packsPage.AddChild(std::move(warn));

  PackForm = std::make_unique<UResourcePackPickerForm>(&theme, lang);
  PackForm->SetPacks(Host ? Host->ListInstalledResourcePacks()
                          : std::vector<InstalledPackInfo>{});
  PackForm->SetSelection(Host ? Host->GetCurrentWorldResourcePackSelection()
                              : ResourcePackSelection{});
  PackForm->SetOnLayoutChanged([this]() { RequestBodyRelayout(); });
  PackForm->BuildInto(packsPage);

  frame->SetScrollPageLayout(
      0, [this](const GuiRect &area) { return MeasureViewRulesHeight(area); },
      [this](const GuiRect &area) { LayoutViewRules(area); });
  frame->SetScrollPageLayout(
      1, [this](const GuiRect &area) { return MeasurePacksHeight(area); },
      [this](const GuiRect &area) { LayoutPacks(area); });

  auto applyBtn = std::make_unique<UGuiButton>(&theme, Tr("Apply"));
  ApplyBtn = applyBtn.get();
  applyBtn->SetOnClick([this]() { OnApply(); });
  frame->AddFooterButton(std::move(applyBtn));

  frame->AddFooterButton(std::make_unique<UGuiButton>(&theme, Tr("Cancel")))
      .SetOnClick(
          [this]()
          {
            if (OnClose)
            {
              OnClose();
            }
          });

  window->AddChild(std::move(frame));
  backdrop->AddChild(std::move(window));
  Root = std::move(backdrop);

  SyncApplyButtonState();
  Relayout();
  DialogFrame->SetActivePage(0);
  NeedsBodyRelayout = false;
}

void UWorldResourcePacksScreen::OnViewportChanged(int width, int height)
{
  const int prevW = ViewportW;
  const int prevH = ViewportH;
  const int prevOx = ContentOffsetX;
  const int prevOy = ContentOffsetY;
  UGuiScreenBase::OnViewportChanged(width, height);
  if (ViewportW == prevW && ViewportH == prevH &&
      ContentOffsetX == prevOx && ContentOffsetY == prevOy)
  {
    return;
  }
  Relayout();
}

void UWorldResourcePacksScreen::RelayoutOnMetricsChange()
{
  UGuiScreenBase::RelayoutOnMetricsChange();
  Relayout();
}

void UWorldResourcePacksScreen::Update(double /*dt*/)
{
  if (NeedsBodyRelayout && DialogFrame)
  {
    NeedsBodyRelayout = false;
    SyncApplyButtonState();
    DialogFrame->RelayoutActivePage();
  }
}

void UWorldResourcePacksScreen::RequestBodyRelayout()
{
  NeedsBodyRelayout = true;
  SyncApplyButtonState();
}

void UWorldResourcePacksScreen::SyncApplyButtonState()
{
  if (ApplyBtn && PackForm)
  {
    ApplyBtn->SetEnabled(PackForm->HasValidSelection());
  }
}

void UWorldResourcePacksScreen::Relayout()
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
  const int ox = GetContentOffsetX();
  const int oy = GetContentOffsetY();
  const int winW = std::min(theme->DialogResourcePacksWidth,
                            std::max(1, ViewportW - theme->DialogMargin));
  const int winH = std::min(theme->DialogResourcePacksHeight,
                            std::max(1, ViewportH - theme->DialogMargin));
  Window->SetBounds(
      {ox + (ViewportW - winW) / 2, oy + (ViewportH - winH) / 2, winW, winH});
  DialogFrame->SetBounds(Window->GetClientArea());
  DialogFrame->LayoutFrame();
}

int UWorldResourcePacksScreen::MeasureViewRulesHeight(const GuiRect &area) const
{
  const int gap = Scaled(12);
  int h = 0;
  if (ViewForm)
  {
    h += ViewForm->MeasureHeight(area) + gap;
  }
  if (ThrowForm)
  {
    h += ThrowForm->MeasureHeight();
  }
  return h;
}

void UWorldResourcePacksScreen::LayoutViewRules(const GuiRect &area) const
{
  const int gap = Scaled(12);
  int y = area.Y;
  if (ViewForm)
  {
    const int viewH = ViewForm->MeasureHeight(area);
    ViewForm->Layout({area.X, y, area.W, viewH});
    y += viewH + gap;
  }
  if (ThrowForm)
  {
    const int th = ThrowForm->MeasureHeight();
    ThrowForm->Layout({area.X, y, area.W, th});
  }
}

int UWorldResourcePacksScreen::MeasurePacksHeight(const GuiRect &area) const
{
  const int gap = Scaled(10);
  int h = 0;
  if (WarningLabel)
  {
    h += WarningLabel->GetPreferredHeight() + gap;
  }
  if (PackForm)
  {
    h += PackForm->MeasureHeight(area);
  }
  return h;
}

void UWorldResourcePacksScreen::LayoutPacks(const GuiRect &area) const
{
  const int gap = Scaled(10);
  int y = area.Y;
  if (WarningLabel)
  {
    const int warnH = WarningLabel->GetPreferredHeight();
    WarningLabel->SetBounds({area.X, y, area.W, warnH});
    y += warnH + gap;
  }
  if (PackForm)
  {
    PackForm->Layout({area.X, y, area.W, PackForm->MeasureHeight(area)});
  }
}

} // namespace cutum
