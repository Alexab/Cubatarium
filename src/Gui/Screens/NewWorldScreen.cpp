#include "Gui/Core/GuiOwnerAction.h"
#include "Core/Memory/CallbackStorageSource.h"
#include "Gui/Widgets/GuiCheckbox.h"
#include "Gui/Widgets/GuiCheckList.h"
#include "Gui/Widgets/GuiSliderField.h"
#include "Gui/Widgets/GuiSlider.h"
#include "Gui/Widgets/GuiTextInput.h"
#include "App/StoredApplicationActions.h"
#include "Gui/Screens/NewWorldScreen.h"
#include "Gui/Core/GuiMetrics.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Interfaces/IUGuiMenuHost.h"
#include "Gui/Layout/GuiLayout.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiDialogFrame.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiScrollView.h"
#include "Gui/Widgets/GuiTabBar.h"
#include "Gui/Widgets/GuiWindow.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiListView.h"
#include "Gui/Widgets/WorldGenSettingsForm.h"
#include "Gui/Widgets/WorldViewSettingsForm.h"
#include "Gui/Widgets/ResourcePackPickerForm.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include <algorithm>
#include <iostream>

namespace cutum
{

namespace
{

GuiGridSpec BuildWorldGridSpec(const GuiMetrics &metrics, int width)
{
  GuiGridSpec spec;
  spec.columns = width < metrics.Dp(680) ? 1 : 2;
  spec.hGap = metrics.Dp(12);
  spec.vGap = metrics.Dp(8);
  spec.Padding = metrics.Dp(4);
  spec.columnWeights = {1, 1};
  return spec;
}

std::pair<int, int> NewWorldWindowSize(const GuiTheme &theme, int viewportW,
                                       int viewportH)
{
  return {std::min(theme.DialogDefaultWidth, viewportW - theme.DialogMargin),
          std::min(theme.DialogDefaultHeight, viewportH - theme.DialogMargin)};
}

} // namespace

UNewWorldScreen::UNewWorldScreen(IUGuiMenuHost *host) : Host(host) {}

UNewWorldScreen::~UNewWorldScreen() = default;

void CreateWorldMenuAction::operator()()const
{
  owner->CreateNewWorldWithSettings(settings,packs,view,gameMode,difficulty);
}

void UNewWorldScreen::OnCreate()
{
  if (!Host || !WorldForm)
  {
    return;
  }
  const ProceduralSettings settings = WorldForm->ReadSettings();
  const WorldViewSettings view =
      ViewForm ? ViewForm->ReadSettings() : WorldViewSettings{};
  const WorldGameMode gameMode = ReadSelectedGameMode();
  const WorldDifficulty difficulty = ReadSelectedDifficulty();
  ResourcePackSelection packs =
      PackForm ? PackForm->ReadSelection() : ResourcePackSelection{};
  if (!PackForm && packs.Primary.empty())
  {
    packs = Host->GetDefaultResourcePackSelection();
  }
  if (packs.Primary.empty())
  {
    // Keep the dialog open but make the failure visible in logs/console.
    std::cerr << "NewWorld: Create ignored — no primary resource pack "
                 "selected."
              << std::endl;
    return;
  }
  if (PackForm && !PackForm->HasValidSelection())
  {
    std::cerr << "NewWorld: Create ignored — resource-pack selection has "
                 "missing dependencies or conflicts."
              << std::endl;
    return;
  }
  // The picker derives its owner from the first checked primary pack. Keep
  // this guard for hosts without a picker and any future alternate entry path.
  if (std::find(packs.Primary.begin(), packs.Primary.end(),
                packs.WorldgenOwner) == packs.Primary.end())
  {
    packs.WorldgenOwner = packs.Primary.front();
  }
  auto create = CreateWorldMenuAction{Host,settings,packs,view,gameMode,difficulty};
  Host->SaveIfNeededAndProceed(create);
}

WorldGameMode UNewWorldScreen::ReadSelectedGameMode() const
{
  if (!GameModeList)
  {
    return WorldGameMode::Creative;
  }
  return GameModeList->GetSelectedIndex() == 1 ? WorldGameMode::Survival
                                               : WorldGameMode::Creative;
}

WorldDifficulty UNewWorldScreen::ReadSelectedDifficulty() const
{
  if (!DifficultyList)
  {
    return WorldDifficulty::Normal;
  }
  switch (DifficultyList->GetSelectedIndex())
  {
  case 0:
    return WorldDifficulty::Peaceful;
  case 1:
    return WorldDifficulty::Easy;
  case 2:
    return WorldDifficulty::Normal;
  case 3:
    return WorldDifficulty::Hard;
  case 4:
    return WorldDifficulty::Hardcore;
  default:
    return WorldDifficulty::Normal;
  }
}

namespace
{
struct CreationCallbacks
{
  size_t count{}, bytes{};
  template<class Owner, class... Args>
  bool Add(const std::function<void(Args...)> &fn, const Owner *owner)
  {
    using Action = GuiOwnerAction<Owner, Args...>;
    const auto source = InspectKnownOwnerCallback<Action>(fn, owner, true);
    if (!source.supported || !source.present || !fn.template target<Action>()->invoke ||
        source.requests > SIZE_MAX - bytes || count == SIZE_MAX) return false;
    ++count;
    bytes += source.requests;
    return true;
  }
};
}

bool UNewWorldScreen::InspectCallbacks(const UGuiContext &ctx, const IUGuiMenuHost *expected,
                                       size_t &count, size_t &bytes) const noexcept
{
  count = bytes = 0;
  if (!expected || expected != Host || Context != &ctx || ctx.GetScreen() != this ||
      typeid(*this) != typeid(UNewWorldScreen) || !Root || typeid(*Root) != typeid(UGuiPanel) ||
      !WorldForm || !ViewForm || !PackForm) return false;
  const auto child = [](const UGuiWidget &parent, size_t index, size_t n, const auto *widget) {
    const auto &items = parent.GetChildren();
    return items.size() == n && widget && items[index].get() == widget &&
           typeid(*items[index]) == typeid(std::remove_pointer_t<decltype(widget)>);
  };
  if (!child(*Root, 0, 1, Window) || !child(*Window, 0, 1, DialogFrame) ||
      !child(*DialogFrame, 0, 3, BodyScroll) || !BodyScroll->GetChildren().empty() ||
      !child(BodyScroll->Content(), 0, 1, WorldPage)) return false;
  const auto &frame = *DialogFrame;
  if (frame.FixedBody != BodyScroll || frame.Scroll || frame.TabBar || !frame.ScrollPages.empty() ||
      !frame.ScrollPageMeasureFns.empty() || !frame.ScrollPageLayoutFns.empty() ||
      frame.FooterButtons.size() != 2) return false;
  CreationCallbacks actions;
  for (size_t i = 0; i < 2; ++i)
  {
    const auto *button = frame.FooterButtons[i];
    if (!child(frame, i + 1, 3, button) || !button->GetChildren().empty() ||
        !actions.Add(button->OnClick, this)) return false;
  }
  if (!actions.Add(BodyScroll->AfterScrollLayout, this) ||
      !actions.Add(WorldForm->OnLayoutChanged, this) ||
      !actions.Add(ViewForm->OnLayoutChanged, this) ||
      !actions.Add(PackForm->OnLayoutChanged, this)) return false;

  // Hidden controls still own callbacks. Walk the scroll content including
  // the view and pack panels, without relying on the focus or visibility list.
  size_t sliders{}, boxes{}, lists{}, packs{}, tabs{}, inputs{};
  const auto visit = [&](auto &self, const UGuiWidget &node, unsigned depth) -> bool {
    if (typeid(node) == typeid(UGuiPanel))
    {
      if (depth > 2) return false;
      for (const auto &item : node.GetChildren())
        if (!item || !self(self, *item, depth + 1)) return false;
      return true;
    }
    if (typeid(node) == typeid(UGuiSliderField))
    {
      const auto &field = static_cast<const UGuiSliderField &>(node);
      ++sliders;
      return child(field, 0, 3, field.Slider) && child(field, 1, 3, field.Input) &&
          child(field, 2, 3, field.Reset) && field.Slider->GetChildren().empty() &&
          field.Input->GetChildren().empty() && field.Reset->GetChildren().empty() &&
          !field.OnChanged && !field.Slider->OnCommit &&
          actions.Add(field.Slider->OnValueChanged, &field) &&
          actions.Add(field.Input->OnEdited, &field) && actions.Add(field.Reset->OnClick, &field);
    }
    if (!node.GetChildren().empty()) return false;
    if (typeid(node) == typeid(UGuiLabel)) return true;
    if (typeid(node) == typeid(UGuiTabBar))
    {
      ++tabs;
      return &node == MainTabs && actions.Add(MainTabs->OnTabChanged, this);
    }
    if (typeid(node) == typeid(UGuiTextInput))
    {
      ++inputs;
      return !static_cast<const UGuiTextInput &>(node).OnEdited;
    }
    if (typeid(node) == typeid(UGuiListView))
    {
      ++lists;
      const auto &list = static_cast<const UGuiListView &>(node);
      if (list.BorrowedItems) return false;
      if (&list == GameModeList || &list == DifficultyList || &list == WorldForm->CaveStyleList)
        return !list.OnSelectionChanged;
      if (&list == ViewForm->ProjectionList) return actions.Add(list.OnSelectionChanged, ViewForm.get());
      return (&list == WorldForm->GeneratorList || &list == WorldForm->PresetList ||
              &list == WorldForm->WorldGenPackList || &list == WorldForm->TerrainBackendList) &&
             actions.Add(list.OnSelectionChanged, WorldForm.get());
    }
    if (typeid(node) == typeid(UGuiCheckList))
    {
      ++packs;
      const auto &list = static_cast<const UGuiCheckList &>(node);
      return (&list == PackForm->PrimaryList || &list == PackForm->SecondaryList) &&
             actions.Add(list.OnChanged, PackForm.get());
    }
    if (typeid(node) != typeid(UGuiCheckbox)) return false;
    ++boxes;
    const auto &box = static_cast<const UGuiCheckbox &>(node);
    if (&box == ViewForm->ShowFpWieldCheckbox) return !box.OnChanged && !box.OnDescriptionHover;
    const bool hint = &box == WorldForm->UnifiedHeightFieldBox || &box == WorldForm->AnalyticValleysBox ||
                      &box == WorldForm->MudflowErosionBox || &box == WorldForm->DensityRefineParityBox;
    return actions.Add(box.OnChanged, WorldForm.get()) &&
           (hint ? actions.Add(box.OnDescriptionHover, WorldForm.get()) : !box.OnDescriptionHover);
  };
  if (!visit(visit, *WorldPage, 0) || sliders != 22 || boxes != 16 || lists != 8 ||
      packs != 2 || tabs != 1 || inputs != 2) return false;
  count = actions.count;
  bytes = actions.bytes;
  return true;
}

void UNewWorldScreen::Build(UGuiContext &ctx)
{
  int w = ctx.GetRenderer().GetWindowWidth();
  int h = ctx.GetRenderer().GetWindowHeight();
  if (w > 0 && h > 0)
  {
    ViewportW = w;
    ViewportH = h;
  }

  const GuiTheme &theme = ctx.GetTheme();
  const ProceduralSettings procSnap =
      Host ? Host->LoadProceduralTemplate() : ProceduralSettings{};

  auto backdrop = std::make_unique<UGuiPanel>(&theme);
  backdrop->SetBounds({0, 0, ViewportW, ViewportH});

  const auto [winW, winH] = NewWorldWindowSize(theme, ViewportW, ViewportH);
  auto window = std::make_unique<UGuiWindow>(&theme, Tr("New World"));
  Window = window.get();
  window->SetBounds(
      {(ViewportW - winW) / 2, (ViewportH - winH) / 2, winW, winH});

  auto frame = std::make_unique<UGuiDialogFrame>(&theme);
  DialogFrame = frame.get();

  auto scroll = std::make_unique<UGuiScrollView>(&theme);
  scroll->SetScrollbarMode(GuiScrollbarMode::Auto);
  BodyScroll = scroll.get();
  scroll->SetAfterScrollLayout(
      GuiOwnerAction{this, +[](UNewWorldScreen *self, UGuiScrollView &sv) { self->LayoutWorldPageInScroll(sv); }});

  auto body = std::make_unique<UGuiPanel>(&theme);
  body->SetDrawBackground(false);
  WorldPage = body.get();

  // Basic / Advanced switch at the very top of the window.
  auto tabs = std::make_unique<UGuiTabBar>(&theme);
  MainTabs = tabs.get();
  tabs->SetTabs({Tr("Basic"), Tr("Advanced")});
  tabs->SetActiveTab(ActiveTab);
  tabs->SetOnTabChanged(GuiOwnerAction{this, +[](UNewWorldScreen *self, int tab) { self->SetActiveTab(tab); }});
  body->AddChild(std::move(tabs));

  auto viewSection = std::make_unique<UGuiLabel>(&theme, Tr("View:"));
  ViewSectionLabel = viewSection.get();
  body->AddChild(std::move(viewSection));
  auto viewPanel = std::make_unique<UGuiPanel>(&theme);
  viewPanel->SetDrawBackground(false);
  ViewPanel = viewPanel.get();
  ViewForm = std::make_unique<UWorldViewSettingsForm>(&theme);
  ViewForm->SetSettings(WorldViewSettings{});
  ViewForm->SetOnLayoutChanged(GuiOwnerAction{this, +[](UNewWorldScreen *self) { self->RequestBodyRelayout(); }});
  ViewForm->BuildInto(*viewPanel);
  body->AddChild(std::move(viewPanel));

  auto modeSection = std::make_unique<UGuiLabel>(&theme, Tr("Game mode:"));
  GameModeSectionLabel = modeSection.get();
  body->AddChild(std::move(modeSection));
  auto modeList = std::make_unique<UGuiListView>(&theme);
  GameModeList = modeList.get();
  GameModeList->SetItems({Tr("Creative"), Tr("Survival")});
  GameModeList->SetSelectedIndex(0);
  GameModeList->SetVisibleRowCount(2);
  body->AddChild(std::move(modeList));

  auto modeDesc = std::make_unique<UGuiLabel>(
      &theme, Tr("Unlimited blocks, fly, no vitals drain.\nBuild freely from the creative palette."));
  modeDesc->SetUseSecondaryColor(true);
  GameModeDescLabel = modeDesc.get();
  body->AddChild(std::move(modeDesc));

  auto difficultySection = std::make_unique<UGuiLabel>(&theme, Tr("Difficulty:"));
  DifficultySectionLabel = difficultySection.get();
  body->AddChild(std::move(difficultySection));
  auto difficultyList = std::make_unique<UGuiListView>(&theme);
  DifficultyList = difficultyList.get();
  DifficultyList->SetItems(
      {Tr("Peaceful"), Tr("Easy"), Tr("Normal"), Tr("Hard"), Tr("Hardcore")});
  DifficultyList->SetSelectedIndex(2);
  DifficultyList->SetVisibleRowCount(5);
  body->AddChild(std::move(difficultyList));

  WorldForm = std::make_unique<UWorldGenSettingsForm>(&theme);
  WorldForm->SetSettings(procSnap);
  WorldForm->SetForNewWorldDefaults();
  WorldForm->UseExternalTabs();
  WorldForm->SetOnLayoutChanged(GuiOwnerAction{this, +[](UNewWorldScreen *self) { self->RequestBodyRelayout(); }});
  WorldForm->BuildInto(*body);
  WorldForm->SetActiveTab(ActiveTab);

  auto packSection = std::make_unique<UGuiLabel>(&theme, Tr("Resource packs:"));
  PackSectionLabel = packSection.get();
  body->AddChild(std::move(packSection));
  auto packPanel = std::make_unique<UGuiPanel>(&theme);
  packPanel->SetDrawBackground(false);
  PackPanel = packPanel.get();
  PackForm = std::make_unique<UResourcePackPickerForm>(&theme);
  PackForm->SetPacks(Host ? Host->ListInstalledResourcePacks()
                          : std::vector<InstalledPackInfo>{});
  PackForm->SetSelection(Host ? Host->GetDefaultResourcePackSelection()
                              : ResourcePackSelection{});
  PackForm->SetOnLayoutChanged(GuiOwnerAction{this, +[](UNewWorldScreen *self) { self->RequestBodyRelayout(); }});
  PackForm->BuildInto(*packPanel);
  body->AddChild(std::move(packPanel));
  ApplyTabVisibility();

  scroll->Content().AddChild(std::move(body));
  frame->SetFixedBody(std::move(scroll));

  frame->AddFooterButton(std::make_unique<UGuiButton>(&theme, Tr("Create")))
      .SetOnClick(GuiOwnerAction{this, +[](UNewWorldScreen *self) { self->OnCreate(); }});
  frame->AddFooterButton(std::make_unique<UGuiButton>(&theme, Tr("Cancel")))
      .SetOnClick(
          GuiOwnerAction{this, +[](UNewWorldScreen *self) { if (self->Host) self->Host->ReturnToMainMenu(); }});

  window->AddChild(std::move(frame));
  backdrop->AddChild(std::move(window));
  Root = std::move(backdrop);
  Relayout();
}

void UNewWorldScreen::OnViewportChanged(int width, int height)
{
  const int prevW = ViewportW;
  const int prevH = ViewportH;
  UGuiScreenBase::OnViewportChanged(width, height);
  if (ViewportW == prevW && ViewportH == prevH)
  {
    return;
  }
  Relayout();
}

void UNewWorldScreen::Update(double /*dt*/)
{
  if (NeedsBodyRelayout && BodyScroll)
  {
    NeedsBodyRelayout = false;
    BodyScroll->LayoutContent(0, 0);
  }
  const bool survival = ReadSelectedGameMode() == WorldGameMode::Survival;
  if (GameModeDescLabel)
  {
    GameModeDescLabel->SetText(
        survival ? Tr("Gather resources, craft, manage hunger and health.\nBlocks and items are limited - dig and loot to survive.")
                 : Tr("Unlimited blocks, fly, no vitals drain.\nBuild freely from the creative palette."));
  }
  ApplyTabVisibility();
  if (survival != DifficultyVisibleCached)
  {
    DifficultyVisibleCached = survival;
    if (BodyScroll)
    {
      BodyScroll->LayoutContent(0, 0);
    }
  }
}

void UNewWorldScreen::RequestBodyRelayout()
{
  NeedsBodyRelayout = true;
}

void UNewWorldScreen::SetActiveTab(int tab)
{
  ActiveTab = tab == 0 ? 0 : 1;
  if (MainTabs)
  {
    MainTabs->SetActiveTab(ActiveTab);
  }
  if (WorldForm)
  {
    WorldForm->SetActiveTab(ActiveTab);
  }
  ApplyTabVisibility();
  if (BodyScroll)
  {
    BodyScroll->SetScrollY(0);
  }
  RequestBodyRelayout();
}

// Basic: game mode, seed, the three sliders and the five checkboxes.
// Advanced: everything else (view, difficulty, generator, packs, ...).
void UNewWorldScreen::ApplyTabVisibility()
{
  const bool basic = ActiveTab == 0;
  const bool survival = ReadSelectedGameMode() == WorldGameMode::Survival;
  const auto show = [](UGuiWidget *w, bool v)
  {
    if (w)
    {
      w->SetVisible(v);
    }
  };
  show(GameModeSectionLabel, basic);
  show(GameModeList, basic);
  show(GameModeDescLabel, basic);
  show(ViewSectionLabel, !basic);
  show(ViewPanel, !basic);
  show(DifficultySectionLabel, !basic && survival);
  show(DifficultyList, !basic && survival);
  show(PackSectionLabel, !basic);
  show(PackPanel, !basic);
}

void UNewWorldScreen::Relayout()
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
  const auto [winW, winH] = NewWorldWindowSize(*theme, ViewportW, ViewportH);
  Window->SetBounds(
      {(ViewportW - winW) / 2, (ViewportH - winH) / 2, winW, winH});
  DialogFrame->SetBounds(Window->GetClientArea());
  DialogFrame->LayoutFrame();
  if (BodyScroll)
  {
    BodyScroll->SetScrollY(0);
    BodyScroll->LayoutContent(0, 0);
  }
}

int UNewWorldScreen::MeasureWorldPageContentHeight(int width) const
{
  if (width <= 0)
  {
    return 0;
  }
  const GuiRect area{0, 0, width, 100000};
  const GuiGridSpec spec = BuildWorldGridSpec(GetMetrics(), width);
  const GuiTheme *theme = GetMetrics().Theme;
  const int section_gap = Scaled(12);
  const int label_h = theme ? theme->TabBarHeight : 28;
  const bool basic = ActiveTab == 0;
  int height = 0;
  if (MainTabs)
  {
    height += label_h + section_gap;
  }
  if (basic && GameModeList && theme)
  {
    height += label_h + GameModeList->GetPreferredHeight() + section_gap;
    if (GameModeDescLabel)
    {
      height += GameModeDescLabel->GetPreferredHeight() + section_gap;
    }
  }
  if (!basic && ViewForm && theme)
  {
    height += label_h + ViewForm->MeasureHeight(area) + section_gap;
  }
  if (!basic && DifficultyList && theme &&
      ReadSelectedGameMode() == WorldGameMode::Survival)
  {
    height += label_h + DifficultyList->GetPreferredHeight() + section_gap;
  }
  if (WorldForm)
  {
    height += WorldForm->MeasureGridHeight(area, spec);
  }
  if (!basic && PackForm && theme)
  {
    height += section_gap + label_h + PackForm->MeasureHeight(area);
  }
  return height;
}

void UNewWorldScreen::LayoutWorldPageInScroll(UGuiScrollView &scroll) const
{
  if (!WorldPage)
  {
    return;
  }
  const GuiRect vp = scroll.GetBounds();
  const int scrollY = scroll.GetScrollY();
  const GuiTheme *theme = GetMetrics().Theme;
  const int content_pad = theme ? theme->ContentPad : 8;
  const GuiRect layoutArea{vp.X + content_pad, vp.Y + content_pad - scrollY,
                           std::max(0, vp.W - 2 * content_pad),
                           std::max(0, vp.H - 2 * content_pad)};
  const int contentH = MeasureWorldPageContentHeight(layoutArea.W);
  const int pageH = std::max(vp.H, contentH + 2 * content_pad);
  WorldPage->SetBounds({vp.X, vp.Y - scrollY, vp.W, pageH});
  LayoutWorldPage(layoutArea);
}

void UNewWorldScreen::LayoutWorldPage(const GuiRect &area) const
{
  if (area.W <= 0)
  {
    return;
  }
  const GuiTheme *theme = GetMetrics().Theme;
  const int section_gap = Scaled(12);
  const int label_h = theme ? theme->TabBarHeight : 28;
  const bool basic = ActiveTab == 0;
  int y = area.Y;

  if (MainTabs)
  {
    MainTabs->SetBounds({area.X, y, area.W, label_h});
    y += label_h + section_gap;
  }

  if (!basic && ViewForm)
  {
    if (ViewSectionLabel)
    {
      ViewSectionLabel->SetBounds({area.X, y, area.W, label_h});
      y += label_h;
    }
    const int viewH = ViewForm->MeasureHeight(area);
    if (ViewPanel)
    {
      ViewPanel->SetBounds({area.X, y, area.W, viewH});
    }
    ViewForm->Layout({area.X, y, area.W, viewH});
    y += viewH + section_gap;
  }

  if (basic && GameModeList)
  {
    if (GameModeSectionLabel)
    {
      GameModeSectionLabel->SetBounds({area.X, y, area.W, label_h});
      y += label_h;
    }
    const int modeH = GameModeList->GetPreferredHeight();
    GameModeList->SetBounds({area.X, y, area.W, modeH});
    y += modeH + section_gap;
  }

  if (basic && GameModeDescLabel)
  {
    const int descH = GameModeDescLabel->GetPreferredHeight();
    GameModeDescLabel->SetBounds({area.X, y, area.W, descH});
    y += descH + section_gap;
  }

  if (!basic && DifficultyList && ReadSelectedGameMode() == WorldGameMode::Survival)
  {
    if (DifficultySectionLabel)
    {
      DifficultySectionLabel->SetBounds({area.X, y, area.W, label_h});
      y += label_h;
    }
    const int difficultyH = DifficultyList->GetPreferredHeight();
    DifficultyList->SetBounds({area.X, y, area.W, difficultyH});
    y += difficultyH + section_gap;
  }

  if (WorldForm)
  {
    const GuiGridSpec spec = BuildWorldGridSpec(GetMetrics(), area.W);
    const int gridH = WorldForm->MeasureGridHeight(area, spec);
    WorldForm->LayoutGrid({area.X, y, area.W, gridH}, spec);
    y += gridH + section_gap;
  }

  if (basic || !PackForm)
  {
    return;
  }
  if (PackSectionLabel)
  {
    PackSectionLabel->SetBounds({area.X, y, area.W, label_h});
    y += label_h;
  }
  const int packH = PackForm->MeasureHeight(area);
  if (PackPanel)
  {
    PackPanel->SetBounds({area.X, y, area.W, packH});
  }
  PackForm->Layout({area.X, y, area.W, packH});
}

} // namespace cutum
