#include "App/StoredApplicationActions.h"
#include "Core/Memory/CallbackStorageSource.h"
#include "Gui/Screens/LoadWorldScreen.h"

#include "Gui/Core/GuiContext.h"

#include "Gui/Core/GuiRenderer.h"

#include "Gui/Interfaces/IUGuiMenuHost.h"

#include "Gui/Widgets/GuiButton.h"

#include "Gui/Widgets/GuiDialogFrame.h"

#include "Gui/Widgets/GuiLabel.h"

#include "Gui/Widgets/GuiListView.h"

#include "Gui/Widgets/GuiPanel.h"

#include "Gui/Widgets/GuiWindow.h"

#include <algorithm>
#include <sstream>

namespace cutum
{

namespace
{

std::string FormatPackList(const std::vector<std::string> &packs, const UGuiContext *ctx)
{
  if (packs.empty())
  {
    return ctx ? ctx->Tr("Resource packs: (defaults)") : "Resource packs: (defaults)";
  }
  std::ostringstream oss;
  oss << (ctx ? ctx->Tr("Resource packs: ") : "Resource packs: ");
  for (size_t i = 0; i < packs.size(); ++i)
  {
    if (i > 0)
    {
      oss << ", ";
    }
    oss << packs[i];
  }
  return oss.str();
}

void UpdatePackSubtitle(IUGuiMenuHost *host, UGuiLabel *label, int index,
                        const UGuiContext *ctx)
{
  if (!host || !label || index < 0)
  {
    return;
  }
  const auto &names = host->GetWorldNames();
  if (index >= static_cast<int>(names.size()))
  {
    return;
  }
  label->SetText(FormatPackList(host->PeekWorldResourcePacks(names[index]), ctx));
}

} // namespace

ULoadWorldScreen::ULoadWorldScreen(IUGuiMenuHost *host)

    : Host(host)

{
}

void LoadWorldMenuAction::operator()()const {owner->LoadSelectedWorld(worldName);}

void ULoadWorldScreen::Selection::operator()(int index) const
{
  UpdatePackSubtitle(owner->Host, owner->PackSubtitle, index, owner->GetContext());
}

void ULoadWorldScreen::Activate::operator()(int /*index*/) const
{
  owner->OnLoad();
}

void ULoadWorldScreen::Cancel::operator()() const
{
  if (owner->Host) owner->Host->ReturnToMainMenu();
}

bool ULoadWorldScreen::InspectCallbacks(const UGuiContext &ctx, const IUGuiMenuHost *expected,
                                       size_t &bytes) const noexcept
{
  bytes = 0;
  if (!expected || Host != expected || Context != &ctx || ctx.GetScreen() != this ||
      typeid(*this) != typeid(ULoadWorldScreen) || !Root || typeid(*Root) != typeid(UGuiPanel))
    return false;
  // Establish ownership from the live tree before following any cached pointer.
  const auto child = [](const UGuiWidget &parent, size_t index, size_t count, const auto *widget) {
    const auto &children = parent.GetChildren();
    return children.size() == count && widget && children[index].get() == widget &&
           typeid(*children[index]) == typeid(std::remove_pointer_t<decltype(widget)>);
  };
  if (!child(*Root, 0, 1, Window) || !child(*Window, 0, 1, DialogFrame) ||
      !child(*DialogFrame, 0, 3, BodyPanel) || !child(*DialogFrame, 1, 3, LoadBtn) ||
      !child(*BodyPanel, 0, 3, List) || !child(*BodyPanel, 1, 3, PackSubtitle) ||
      !child(*BodyPanel, 2, 3, EmptyLabel)) return false;
  const auto &frame = *DialogFrame;
  if (frame.GetFixedBody() != BodyPanel || frame.GetScrollView() ||
      frame.GetTabBar() || !frame.GetScrollPages().empty() ||
      !frame.GetScrollPageMeasureFns().empty() ||
      !frame.GetScrollPageLayoutFns().empty() ||
      frame.GetFooterButtons().size() != 2 ||
      frame.GetFooterButtons()[0] != LoadBtn ||
      !child(frame, 2, 3, frame.GetFooterButtons()[1]) ||
      List->GetBorrowedItems())
    return false;
  const auto *cancel = frame.GetFooterButtons()[1];
  if (!List->GetChildren().empty() || !PackSubtitle->GetChildren().empty() ||
      !EmptyLabel->GetChildren().empty() || !LoadBtn->GetChildren().empty() ||
      !cancel->GetChildren().empty())
    return false;
  const auto select = InspectKnownOwnerCallback<Selection>(
      List->GetOnSelectionChanged(), this, true);
  const auto activate = InspectKnownOwnerCallback<Activate>(
      List->GetOnItemActivated(), this, true);
  const auto load =
      InspectKnownOwnerCallback<Load>(LoadBtn->GetOnClick(), this, true);
  const auto back =
      InspectKnownOwnerCallback<Cancel>(cancel->GetOnClick(), this, true);
  if (!select.supported || !select.present || !activate.supported || !activate.present ||
      !load.supported || !load.present || !back.supported || !back.present) return false;
  bytes = select.requests + activate.requests + load.requests + back.requests;
  return true;
}

void ULoadWorldScreen::OnLoad()

{

  if (!Host || !List)
  {

    return;
  }

  const int idx = List->GetSelectedIndex();

  if (idx < 0)
  {

    return;
  }

  const auto &names = Host->GetWorldNames();

  if (idx >= static_cast<int>(names.size()))
  {

    return;
  }

  const std::string worldName = names[static_cast<size_t>(idx)];

  Host->SaveIfNeededAndProceed(LoadWorldMenuAction{Host,worldName});
}

void ULoadWorldScreen::Build(UGuiContext &ctx)

{

  int w = ctx.GetRenderer().GetWindowWidth();

  int h = ctx.GetRenderer().GetWindowHeight();

  if (w > 0 && h > 0)
  {

    ViewportW = w;

    ViewportH = h;
  }

  if (Host)
  {

    Host->RefreshWorldList();
  }

  const GuiTheme &theme = ctx.GetTheme();
  const std::vector<std::string> emptyWorlds;
  const std::vector<std::string> &worlds =
      Host ? Host->GetWorldNames() : emptyWorlds;

  auto backdrop = std::make_unique<UGuiPanel>(&theme);
  backdrop->SetBounds({0, 0, ViewportW, ViewportH});

  const int winW =
      std::min(Scaled(520), std::max(1, ViewportW - theme.DialogMargin));
  const int winH =
      std::min(Scaled(420), std::max(1, ViewportH - theme.DialogMargin));
  auto window = std::make_unique<UGuiWindow>(&theme, Tr("Load World"));
  Window = window.get();
  window->SetBounds(
      {(ViewportW - winW) / 2, (ViewportH - winH) / 2, winW, winH});

  auto frame = std::make_unique<UGuiDialogFrame>(&theme);
  DialogFrame = frame.get();

  auto bodyPanel = std::make_unique<UGuiPanel>(&theme);
  bodyPanel->SetDrawBackground(false);
  BodyPanel = bodyPanel.get();

  auto list = std::make_unique<UGuiListView>(&theme);
  List = list.get();
  list->SetItems(worlds);
  list->SetVisible(!worlds.empty());
  if (!worlds.empty())
  {
    list->SetSelectedIndex(0);
  }
  List->SetOnSelectionChanged(Selection{this});
  List->SetOnItemActivated(Activate{this});
  bodyPanel->AddChild(std::move(list));

  auto packSubtitle = std::make_unique<UGuiLabel>(&theme, "");
  PackSubtitle = packSubtitle.get();
  packSubtitle->SetTextAlign(GuiTextAlign::Left);
  packSubtitle->SetUseSecondaryColor(true);
  packSubtitle->SetVisible(!worlds.empty());
  bodyPanel->AddChild(std::move(packSubtitle));
  if (Host && !worlds.empty())
  {
    UpdatePackSubtitle(Host, PackSubtitle, 0, &ctx);
  }

  auto empty = std::make_unique<UGuiLabel>(&theme, Tr("No saved worlds."));
  EmptyLabel = empty.get();
  empty->SetTextAlign(GuiTextAlign::Center);
  empty->SetUseSecondaryColor(true);
  empty->SetVisible(worlds.empty());
  bodyPanel->AddChild(std::move(empty));

  frame->SetFixedBody(std::move(bodyPanel));

  auto loadBtn = std::make_unique<UGuiButton>(&theme, Tr("Load"));
  LoadBtn = loadBtn.get();
  loadBtn->SetEnabled(!worlds.empty());
  loadBtn->SetOnClick(Load{this});
  frame->AddFooterButton(std::move(loadBtn));

  frame->AddFooterButton(std::make_unique<UGuiButton>(&theme, Tr("Cancel")))
      .SetOnClick(Cancel{this});

  window->AddChild(std::move(frame));
  backdrop->AddChild(std::move(window));
  Root = std::move(backdrop);
  Relayout();
}

void ULoadWorldScreen::OnViewportChanged(int width, int height)
{
  UGuiScreenBase::OnViewportChanged(width, height);
  Relayout();
}

void ULoadWorldScreen::Relayout()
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
  const int winW =
      std::min(Scaled(520), std::max(1, ViewportW - theme->DialogMargin));
  const int winH =
      std::min(Scaled(420), std::max(1, ViewportH - theme->DialogMargin));
  Window->SetBounds(
      {(ViewportW - winW) / 2, (ViewportH - winH) / 2, winW, winH});
  DialogFrame->SetBounds(Window->GetClientArea());
  DialogFrame->LayoutFrame();

  if (BodyPanel && List && PackSubtitle)
  {
    const GuiRect area = BodyPanel->GetBounds();
    const int subH =
        std::max(theme->FontSizeBody + theme->Padding,
                 PackSubtitle->GetPreferredHeight());
    const int gap = std::max(4, theme->Padding / 2);
    const int listAvailH = std::max(0, area.H - subH - gap);
    const int rowH = std::max(1, UGuiScrollableListBase::ComputeRowHeightForTheme(theme));
    List->SetVisibleRowCount(std::clamp(listAvailH / rowH, 1, 5));
    List->SetBounds({area.X, area.Y, area.W, listAvailH});
    PackSubtitle->SetBounds({area.X, area.Y + area.H - subH, area.W, subH});
    if (EmptyLabel)
    {
      const int emptyH = EmptyLabel->GetPreferredHeight();
      EmptyLabel->SetBounds(
          {area.X, area.Y + std::max(0, (area.H - emptyH) / 2), area.W, emptyH});
    }
  }
}

} // namespace cutum
