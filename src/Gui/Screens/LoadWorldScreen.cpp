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
  if (!child(*Root, 0, 1, Window) || !child(*Window, 0, 2, EmptyLabel) ||
      !child(*Window, 1, 2, DialogFrame) || !child(*DialogFrame, 0, 3, BodyPanel) ||
      !child(*DialogFrame, 1, 3, LoadBtn) || !child(*BodyPanel, 0, 2, List) ||
      !child(*BodyPanel, 1, 2, PackSubtitle)) return false;
  const auto &frame = *DialogFrame;
  if (frame.FixedBody != BodyPanel || frame.Scroll || frame.TabBar || !frame.ScrollPages.empty() ||
      !frame.ScrollPageMeasureFns.empty() || !frame.ScrollPageLayoutFns.empty() ||
      frame.FooterButtons.size() != 2 || frame.FooterButtons[0] != LoadBtn ||
      !child(frame, 2, 3, frame.FooterButtons[1]) || List->BorrowedItems) return false;
  const auto *cancel = frame.FooterButtons[1];
  if (!List->GetChildren().empty() || !PackSubtitle->GetChildren().empty() ||
      !EmptyLabel->GetChildren().empty() || !LoadBtn->GetChildren().empty() ||
      !cancel->GetChildren().empty()) return false;
  const auto select = InspectKnownOwnerCallback<Selection>(List->OnSelectionChanged, this, true);
  const auto load = InspectKnownOwnerCallback<Load>(LoadBtn->OnClick, this, true);
  const auto back = InspectKnownOwnerCallback<Cancel>(cancel->OnClick, this, true);
  if (!select.supported || !select.present || !load.supported || !load.present ||
      !back.supported || !back.present) return false;
  bytes = select.requests + load.requests + back.requests;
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

  const auto &worlds =
      Host ? Host->GetWorldNames() : std::vector<std::string>{};

  auto backdrop = std::make_unique<UGuiPanel>(&theme);

  backdrop->SetBounds({0, 0, ViewportW, ViewportH});

  const int winW = std::min(480, ViewportW - 40);

  const int winH = std::min(400, ViewportH - 40);

  auto window = std::make_unique<UGuiWindow>(&theme, Tr("Load World"));

  Window = window.get();

  window->SetBounds(
      {(ViewportW - winW) / 2, (ViewportH - winH) / 2, winW, winH});

  auto frame = std::make_unique<UGuiDialogFrame>(&theme);

  DialogFrame = frame.get();

  auto bodyPanel = std::make_unique<UGuiPanel>(&theme);
  BodyPanel = bodyPanel.get();

  auto list = std::make_unique<UGuiListView>(&theme);

  List = list.get();

  list->SetItems(worlds);

  if (!worlds.empty())
  {

    list->SetSelectedIndex(0);
  }

  bodyPanel->AddChild(std::move(list));

  auto packSubtitle = std::make_unique<UGuiLabel>(&theme, "");
  PackSubtitle = packSubtitle.get();
  packSubtitle->SetTextAlign(GuiTextAlign::Left);
  bodyPanel->AddChild(std::move(packSubtitle));
  if (Host && !worlds.empty())
  {
    UpdatePackSubtitle(Host, PackSubtitle, 0, &ctx);
  }
  List->SetOnSelectionChanged(Selection{this});

  frame->SetFixedBody(std::move(bodyPanel));

  auto empty = std::make_unique<UGuiLabel>(&theme, Tr("No saved worlds."));

  EmptyLabel = empty.get();

  empty->SetVisible(worlds.empty());

  window->AddChild(std::move(empty));

  auto loadBtn = std::make_unique<UGuiButton>(&theme, Tr("Load"));

  LoadBtn = loadBtn.get();

  loadBtn->SetEnabled(!worlds.empty());
  loadBtn->SetOnClick(Load{this});
  frame->AddFooterButton(std::move(loadBtn));

  frame->AddFooterButton(std::make_unique<UGuiButton>(&theme, Tr("Cancel"))).SetOnClick(Cancel{this});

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

  const int winW = std::min(480, ViewportW - 40);

  const int winH = std::min(400, ViewportH - 40);

  Window->SetBounds(
      {(ViewportW - winW) / 2, (ViewportH - winH) / 2, winW, winH});

  DialogFrame->SetBounds(Window->GetClientArea());

  DialogFrame->LayoutFrame();

  if (BodyPanel && List && PackSubtitle)
  {
    const GuiRect area = BodyPanel->GetBounds();
    constexpr int subH = 22;
    List->SetBounds({area.X, area.Y, area.W, std::max(0, area.H - subH - 4)});
    PackSubtitle->SetBounds(
        {area.X, area.Y + area.H - subH, area.W, subH});
  }

  if (EmptyLabel)
  {

    const GuiRect client = Window->GetClientArea();

    EmptyLabel->SetBounds({client.X + 16, client.Y + 24, client.W - 32, 24});
  }
}

} // namespace cutum
