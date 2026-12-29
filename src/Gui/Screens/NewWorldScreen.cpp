#include "Gui/Screens/NewWorldScreen.h"
#include "App/StoredApplicationActions.h"
#include "Core/Memory/CallbackStorageSource.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiMetrics.h"
#include "Gui/Core/GuiOwnerAction.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Interfaces/IUGuiMenuHost.h"
#include "Gui/Layout/GuiLayout.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiCheckList.h"
#include "Gui/Widgets/GuiCheckbox.h"
#include "Gui/Widgets/GuiDialogFrame.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiListView.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiScrollView.h"
#include "Gui/Widgets/GuiSlider.h"
#include "Gui/Widgets/GuiSliderField.h"
#include "Gui/Widgets/GuiTabBar.h"
#include "Gui/Widgets/GuiTextInput.h"
#include "Gui/Widgets/GuiWindow.h"
#include "Gui/Widgets/ResourcePackPickerForm.h"
#include "Gui/Widgets/WorldGenSettingsForm.h"
#include "Gui/Widgets/WorldViewSettingsForm.h"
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
  return {std::min(theme.DialogDefaultWidth,
                   std::max(1, viewportW - theme.DialogMargin)),
          std::min(theme.DialogDefaultHeight,
                   std::max(1, viewportH - theme.DialogMargin))};
}

struct CreationCallbacks
{
  size_t count{}, bytes{};

  template <class Owner, class... Args>
  bool Add(const std::function<void(Args...)> &fn, const Owner *owner)
  {
    using Action = GuiOwnerAction<Owner, Args...>;
    const auto source = InspectKnownOwnerCallback<Action>(fn, owner, true);
    if (!source.supported || !source.present ||
        !fn.template target<Action>()->invoke ||
        source.requests > SIZE_MAX - bytes || count == SIZE_MAX)
    {
      return false;
    }
    ++count;
    bytes += source.requests;
    return true;
  }

  template <class Owner, class Result, class... Args>
  bool AddQuery(const std::function<Result(Args...)> &fn, const Owner *owner)
  {
    using Query = GuiOwnerQuery<Owner, Result, Args...>;
    const auto source = InspectKnownOwnerCallback<Query>(fn, owner, true);
    if (!source.supported || !source.present ||
        !fn.template target<Query>()->invoke ||
        source.requests > SIZE_MAX - bytes || count == SIZE_MAX)
    {
      return false;
    }
    ++count;
    bytes += source.requests;
    return true;
  }
};

} // namespace

UNewWorldScreen::UNewWorldScreen(IUGuiMenuHost *host) : Host(host) {}

UNewWorldScreen::~UNewWorldScreen() = default;

void CreateWorldMenuAction::operator()() const
{
  NewWorldRequest request;
  request.Settings = settings;
  request.Selection = packs;
  request.View = view;
  request.GameMode = gameMode;
  request.Difficulty = difficulty;
  owner->CreateNewWorld(request);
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
  if (packs.Primary.empty() || (PackForm && !PackForm->HasValidSelection()))
  {
    SyncPackValidationState();
    if (DialogFrame)
    {
      DialogFrame->SetActivePage(2);
    }
    std::cerr << "NewWorld: Create ignored — resource-pack selection is "
                 "invalid."
              << std::endl;
    return;
  }
  if (std::find(packs.Primary.begin(), packs.Primary.end(),
                packs.WorldgenOwner) == packs.Primary.end())
  {
    packs.WorldgenOwner = packs.Primary.front();
  }
  auto create =
      CreateWorldMenuAction{Host, settings, packs, view, gameMode, difficulty};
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

bool UNewWorldScreen::InspectCallbacks(const UGuiContext &ctx,
                                       const IUGuiMenuHost *expected,
                                       size_t &count,
                                       size_t &bytes) const noexcept
{
  count = bytes = 0;
  if (!expected || expected != Host || Context != &ctx ||
      ctx.GetScreen() != this || typeid(*this) != typeid(UNewWorldScreen) ||
      !Root || typeid(*Root) != typeid(UGuiPanel) || !WorldForm || !ViewForm ||
      !PackForm)
  {
    return false;
  }
  const auto child =
      [](const UGuiWidget &parent, size_t index, size_t n, const auto *widget)
  {
    const auto &items = parent.GetChildren();
    return items.size() == n && widget && items[index].get() == widget &&
           typeid(*items[index]) ==
               typeid(std::remove_pointer_t<decltype(widget)>);
  };
  if (!child(*Root, 0, 1, Window) || !child(*Window, 0, 1, DialogFrame))
  {
    return false;
  }
  const auto &frame = *DialogFrame;
  if (frame.GetFixedBody() || !frame.GetTabBar() || !frame.GetScrollView() ||
      frame.GetScrollPages().size() != 3 ||
      frame.GetScrollPageMeasureFns().size() != 3 ||
      frame.GetScrollPageLayoutFns().size() != 3 ||
      frame.GetFooterButtons().size() != 2 ||
      frame.GetScrollPages()[0] != GeneralPage ||
      frame.GetScrollPages()[1] != WorldgenPage ||
      frame.GetScrollPages()[2] != ViewPacksPage ||
      !child(frame, 0, 4, frame.GetTabBar()) ||
      !child(frame, 1, 4, frame.GetScrollView()) ||
      !frame.GetScrollView()->GetChildren().empty() ||
      !child(frame.GetScrollView()->Content(), 0, 3, GeneralPage) ||
      !child(frame.GetScrollView()->Content(), 1, 3, WorldgenPage) ||
      !child(frame.GetScrollView()->Content(), 2, 3, ViewPacksPage))
  {
    return false;
  }

  CreationCallbacks actions;
  if (!actions.Add(frame.GetTabBar()->GetOnTabChanged(), &frame) ||
      !actions.Add(frame.GetOnTabChangedCallback(), this) ||
      !actions.Add(frame.GetScrollView()->GetAfterScrollLayout(), &frame))
  {
    return false;
  }
  for (size_t i = 0; i < 3; ++i)
  {
    if (!actions.AddQuery(frame.GetScrollPageMeasureFns()[i], this) ||
        !actions.Add(frame.GetScrollPageLayoutFns()[i], this))
    {
      return false;
    }
  }
  for (size_t i = 0; i < 2; ++i)
  {
    const auto *button = frame.GetFooterButtons()[i];
    if (!child(frame, i + 2, 4, button) || !button->GetChildren().empty() ||
        !actions.Add(button->GetOnClick(), this))
    {
      return false;
    }
  }
  if (!actions.Add(WorldForm->GetOnLayoutChanged(), this) ||
      !actions.Add(ViewForm->GetOnLayoutChanged(), this) ||
      !actions.Add(PackForm->GetOnLayoutChanged(), this))
  {
    return false;
  }

  // Hidden pages and controls still own callbacks. Walk all three pages.
  size_t sliders{}, boxes{}, lists{}, packs{}, buttons{}, inputs{};
  const auto visit = [&](auto &self, const UGuiWidget &node,
                         unsigned depth) -> bool
  {
    if (typeid(node) == typeid(UGuiPanel))
    {
      if (depth > 3)
      {
        return false;
      }
      for (const auto &item : node.GetChildren())
      {
        if (!item || !self(self, *item, depth + 1))
        {
          return false;
        }
      }
      return true;
    }
    if (typeid(node) == typeid(UGuiSliderField))
    {
      const auto &field = static_cast<const UGuiSliderField &>(node);
      ++sliders;
      return child(field, 0, 3, field.GetSlider()) &&
             child(field, 1, 3, field.GetInput()) &&
             child(field, 2, 3, field.GetResetButton()) &&
             field.GetSlider()->GetChildren().empty() &&
             field.GetInput()->GetChildren().empty() &&
             field.GetResetButton()->GetChildren().empty() &&
             !field.GetOnChanged() && !field.GetSlider()->GetOnCommit() &&
             actions.Add(field.GetSlider()->GetOnValueChanged(), &field) &&
             actions.Add(field.GetInput()->GetOnEdited(), &field) &&
             actions.Add(field.GetResetButton()->GetOnClick(), &field);
    }
    if (!node.GetChildren().empty())
    {
      return false;
    }
    if (typeid(node) == typeid(UGuiLabel))
    {
      return true;
    }
    if (typeid(node) == typeid(UGuiButton))
    {
      ++buttons;
      const auto &btn = static_cast<const UGuiButton &>(node);
      return WorldForm->IsResetPresetButton(&btn) &&
             actions.Add(btn.GetOnClick(), WorldForm.get());
    }
    if (typeid(node) == typeid(UGuiTextInput))
    {
      ++inputs;
      const auto &in = static_cast<const UGuiTextInput &>(node);
      return !in.GetOnEdited() && !in.GetOnSubmit();
    }
    if (typeid(node) == typeid(UGuiListView))
    {
      ++lists;
      const auto &list = static_cast<const UGuiListView &>(node);
      if (list.GetBorrowedItems() || list.GetOnItemActivated())
      {
        return false;
      }
      if (&list == GameModeList)
      {
        return actions.Add(list.GetOnSelectionChanged(), this);
      }
      if (&list == DifficultyList || WorldForm->IsCaveStyleList(&list))
      {
        return !list.GetOnSelectionChanged();
      }
      if (&list == ViewForm->GetProjectionList())
      {
        return actions.Add(list.GetOnSelectionChanged(), ViewForm.get());
      }
      return WorldForm->IsOwnedCallbackList(&list) &&
             actions.Add(list.GetOnSelectionChanged(), WorldForm.get());
    }
    if (typeid(node) == typeid(UGuiCheckList))
    {
      ++packs;
      const auto &list = static_cast<const UGuiCheckList &>(node);
      return (&list == PackForm->GetPrimaryList() ||
              &list == PackForm->GetSecondaryList()) &&
             actions.Add(list.GetOnChanged(), PackForm.get());
    }
    if (typeid(node) != typeid(UGuiCheckbox))
    {
      return false;
    }
    ++boxes;
    const auto &box = static_cast<const UGuiCheckbox &>(node);
    if (&box == ViewForm->GetShowFpWieldCheckbox())
    {
      return !box.GetOnChanged() && !box.GetOnDescriptionHover();
    }
    const bool hint = WorldForm->IsTerrainQualityHintCheckbox(&box);
    return actions.Add(box.GetOnChanged(), WorldForm.get()) &&
           (hint ? actions.Add(box.GetOnDescriptionHover(), WorldForm.get())
                 : !box.GetOnDescriptionHover());
  };
  for (const UGuiPanel *page : {GeneralPage, WorldgenPage, ViewPacksPage})
  {
    if (!visit(visit, *page, 0))
    {
      return false;
    }
  }
  if (sliders != 22 || boxes != 16 || lists != 8 || packs != 2 ||
      buttons != 1 || inputs != 2)
  {
    return false;
  }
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
  const UiLanguage lang = ctx.GetLanguage();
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
  frame->SetScrollbarMode(GuiScrollbarMode::Auto);
  frame->CreateTabBar({Tr("Basic"), Tr("Worldgen"), Tr("View & Packs")},
                      GuiOwnerAction{this, +[](UNewWorldScreen *self, int tab)
                                           { self->OnTabSwitched(tab); }});

  // ---- Page 0: Basic / General -----------------------------------------
  UGuiPanel &general = frame->AddScrollPage();
  GeneralPage = &general;

  auto modeSection = std::make_unique<UGuiLabel>(&theme, Tr("Game mode:"));
  GameModeSectionLabel = modeSection.get();
  general.AddChild(std::move(modeSection));

  auto modeList = std::make_unique<UGuiListView>(&theme);
  GameModeList = modeList.get();
  GameModeList->SetItems({Tr("Creative"), Tr("Survival")});
  GameModeList->SetSelectedIndex(0);
  GameModeList->SetVisibleRowCount(2);
  GameModeList->SetOnSelectionChanged(
      GuiOwnerAction{this, +[](UNewWorldScreen *self, int index)
                           { self->OnGameModeChanged(index); }});
  general.AddChild(std::move(modeList));

  auto modeDesc = std::make_unique<UGuiLabel>(
      &theme, Tr("Unlimited blocks, fly, no vitals drain.\nBuild freely from "
                 "the creative palette."));
  modeDesc->SetUseSecondaryColor(true);
  GameModeDescLabel = modeDesc.get();
  general.AddChild(std::move(modeDesc));

  auto difficultySection =
      std::make_unique<UGuiLabel>(&theme, Tr("Difficulty:"));
  DifficultySectionLabel = difficultySection.get();
  difficultySection->SetVisible(false);
  general.AddChild(std::move(difficultySection));

  auto difficultyList = std::make_unique<UGuiListView>(&theme);
  DifficultyList = difficultyList.get();
  DifficultyList->SetItems(
      {Tr("Peaceful"), Tr("Easy"), Tr("Normal"), Tr("Hard"), Tr("Hardcore")});
  DifficultyList->SetSelectedIndex(2);
  DifficultyList->SetVisibleRowCount(5);
  DifficultyList->SetVisible(false);
  general.AddChild(std::move(difficultyList));

  // ---- Page 1: Worldgen customization ----------------------------------
  UGuiPanel &worldgen = frame->AddScrollPage();
  WorldgenPage = &worldgen;

  WorldForm = std::make_unique<UWorldGenSettingsForm>(&theme, lang);
  WorldForm->SetSettings(procSnap);
  WorldForm->SetForNewWorldDefaults();
  WorldForm->SetOnLayoutChanged(GuiOwnerAction{
      this, +[](UNewWorldScreen *self) { self->RequestBodyRelayout(); }});
  WorldForm->BuildSplitInto(general, worldgen);

  auto packError = std::make_unique<UGuiLabel>(
      &theme, Tr("Fix resource pack selection on View & Packs tab."));
  packError->SetVisible(false);
  PackErrorLabel = packError.get();
  general.AddChild(std::move(packError));

  // ---- Page 2: View & Resource packs -----------------------------------
  UGuiPanel &viewPacks = frame->AddScrollPage();
  ViewPacksPage = &viewPacks;

  auto viewSection = std::make_unique<UGuiLabel>(&theme, Tr("View:"));
  ViewSectionLabel = viewSection.get();
  viewPacks.AddChild(std::move(viewSection));

  auto viewPanel = std::make_unique<UGuiPanel>(&theme);
  viewPanel->SetDrawBackground(false);
  ViewPanel = viewPanel.get();
  ViewForm = std::make_unique<UWorldViewSettingsForm>(&theme, lang);
  ViewForm->SetSettings(WorldViewSettings{});
  ViewForm->SetOnLayoutChanged(GuiOwnerAction{
      this, +[](UNewWorldScreen *self) { self->RequestBodyRelayout(); }});
  ViewForm->BuildInto(*viewPanel);
  viewPacks.AddChild(std::move(viewPanel));

  auto packSection = std::make_unique<UGuiLabel>(&theme, Tr("Resource packs:"));
  PackSectionLabel = packSection.get();
  viewPacks.AddChild(std::move(packSection));

  auto packPanel = std::make_unique<UGuiPanel>(&theme);
  packPanel->SetDrawBackground(false);
  PackPanel = packPanel.get();
  PackForm = std::make_unique<UResourcePackPickerForm>(&theme, lang);
  PackForm->SetPacks(Host ? Host->ListInstalledResourcePacks()
                          : std::vector<InstalledPackInfo>{});
  PackForm->SetSelection(Host ? Host->GetDefaultResourcePackSelection()
                              : ResourcePackSelection{});
  PackForm->SetOnLayoutChanged(GuiOwnerAction{
      this, +[](UNewWorldScreen *self) { self->RequestBodyRelayout(); }});
  PackForm->BuildInto(*packPanel);
  viewPacks.AddChild(std::move(packPanel));

  frame->SetScrollPageLayout(
      0,
      GuiOwnerQuery{this, +[](UNewWorldScreen *self, const GuiRect &area)
                          { return self->MeasureGeneralPageHeight(area); }},
      GuiOwnerAction{this, +[](UNewWorldScreen *self, const GuiRect &area)
                           { self->LayoutGeneralPage(area); }});
  frame->SetScrollPageLayout(
      1,
      GuiOwnerQuery{this, +[](UNewWorldScreen *self, const GuiRect &area)
                          { return self->MeasureWorldgenPageHeight(area); }},
      GuiOwnerAction{this, +[](UNewWorldScreen *self, const GuiRect &area)
                           { self->LayoutWorldgenPage(area); }});
  frame->SetScrollPageLayout(
      2,
      GuiOwnerQuery{this, +[](UNewWorldScreen *self, const GuiRect &area)
                          { return self->MeasureViewPacksPageHeight(area); }},
      GuiOwnerAction{this, +[](UNewWorldScreen *self, const GuiRect &area)
                           { self->LayoutViewPacksPage(area); }});

  auto createBtn = std::make_unique<UGuiButton>(&theme, Tr("Create"));
  CreateBtn = createBtn.get();
  createBtn->SetOnClick(
      GuiOwnerAction{this, +[](UNewWorldScreen *self) { self->OnCreate(); }});
  frame->AddFooterButton(std::move(createBtn));

  frame->AddFooterButton(std::make_unique<UGuiButton>(&theme, Tr("Cancel")))
      .SetOnClick(GuiOwnerAction{this, +[](UNewWorldScreen *self)
                                       {
                                         if (self->Host)
                                         {
                                           self->Host->ReturnToMainMenu();
                                         }
                                       }});

  window->AddChild(std::move(frame));
  backdrop->AddChild(std::move(window));
  Root = std::move(backdrop);

  SyncPackValidationState();
  Relayout();
  DialogFrame->SetActivePage(0);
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

void UNewWorldScreen::RelayoutOnMetricsChange()
{
  UGuiScreenBase::RelayoutOnMetricsChange();
  Relayout();
}

void UNewWorldScreen::Update(double /*dt*/)
{
  if (NeedsBodyRelayout && DialogFrame)
  {
    NeedsBodyRelayout = false;
    SyncPackValidationState();
    DialogFrame->RelayoutActivePage();
  }
}

void UNewWorldScreen::RequestBodyRelayout()
{
  NeedsBodyRelayout = true;
  SyncPackValidationState();
}

void UNewWorldScreen::OnTabSwitched(int /*tab*/)
{
  if (Context)
  {
    Context->ClearFocusIfHidden();
  }
}

void UNewWorldScreen::OnGameModeChanged(int /*index*/)
{
  const bool survival = ReadSelectedGameMode() == WorldGameMode::Survival;
  if (GameModeDescLabel)
  {
    GameModeDescLabel->SetText(
        survival ? Tr("Gather resources, craft, manage hunger and "
                      "health.\nBlocks and items are limited - dig and loot "
                      "to survive.")
                 : Tr("Unlimited blocks, fly, no vitals drain.\nBuild freely "
                      "from the creative palette."));
  }
  if (DifficultySectionLabel)
  {
    DifficultySectionLabel->SetVisible(survival);
  }
  if (DifficultyList)
  {
    DifficultyList->SetVisible(survival);
  }
  RequestBodyRelayout();
}

void UNewWorldScreen::SyncPackValidationState()
{
  const bool valid = !PackForm || PackForm->HasValidSelection();
  if (CreateBtn)
  {
    CreateBtn->SetEnabled(valid);
  }
  if (PackErrorLabel)
  {
    PackErrorLabel->SetVisible(!valid);
  }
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
  if (Root)
  {
    Root->SetBounds({0, 0, ViewportW, ViewportH});
  }
  const auto [winW, winH] = NewWorldWindowSize(*theme, ViewportW, ViewportH);
  Window->SetBounds(
      {(ViewportW - winW) / 2, (ViewportH - winH) / 2, winW, winH});
  DialogFrame->SetBounds(Window->GetClientArea());
  DialogFrame->LayoutFrame();
}

int UNewWorldScreen::MeasureGeneralPageHeight(const GuiRect &area) const
{
  if (area.W <= 0)
  {
    return 0;
  }
  const GuiTheme *theme = GetMetrics().Theme;
  const int gap = Scaled(8);
  const int labelH = theme ? theme->FontSizeBody + theme->Padding : 28;
  const GuiGridSpec spec = BuildWorldGridSpec(GetMetrics(), area.W);
  int height = 0;

  if (GameModeList)
  {
    if (spec.columns > 1)
    {
      height += std::max(labelH, GameModeList->GetPreferredHeight()) + gap;
    }
    else
    {
      height += labelH + GameModeList->GetPreferredHeight() + gap;
    }
  }
  if (GameModeDescLabel)
  {
    height += GameModeDescLabel->GetPreferredHeight() + gap;
  }
  if (DifficultyList && DifficultyList->IsVisible())
  {
    if (spec.columns > 1)
    {
      height += std::max(labelH, DifficultyList->GetPreferredHeight()) + gap;
    }
    else
    {
      height += labelH + DifficultyList->GetPreferredHeight() + gap;
    }
  }
  if (WorldForm)
  {
    height += WorldForm->MeasureBasicGridHeight(area, spec);
  }
  if (PackErrorLabel && PackErrorLabel->IsVisible())
  {
    height += gap + PackErrorLabel->GetPreferredHeight();
  }
  return height;
}

void UNewWorldScreen::LayoutGeneralPage(const GuiRect &area) const
{
  if (area.W <= 0)
  {
    return;
  }
  const GuiTheme *theme = GetMetrics().Theme;
  const int gap = Scaled(8);
  const int labelH = theme ? theme->FontSizeBody + theme->Padding : 28;
  const GuiGridSpec spec = BuildWorldGridSpec(GetMetrics(), area.W);
  int y = area.Y;

  auto placeRow = [&](UGuiLabel *label, UGuiWidget *control, int ctrlH)
  {
    if (spec.columns > 1)
    {
      const int colW = std::max(1, (area.W - spec.hGap) / 2);
      const int rowH = std::max(labelH, ctrlH);
      if (label)
      {
        label->SetBounds({area.X, y, colW, labelH});
      }
      if (control)
      {
        control->SetBounds({area.X + colW + spec.hGap, y, colW, ctrlH});
      }
      y += rowH + gap;
    }
    else
    {
      if (label)
      {
        label->SetBounds({area.X, y, area.W, labelH});
        y += labelH;
      }
      if (control)
      {
        control->SetBounds({area.X, y, area.W, ctrlH});
        y += ctrlH + gap;
      }
    }
  };

  if (GameModeList)
  {
    placeRow(GameModeSectionLabel, GameModeList,
             GameModeList->GetPreferredHeight());
  }
  if (GameModeDescLabel)
  {
    const int descH = GameModeDescLabel->GetPreferredHeight();
    GameModeDescLabel->SetBounds({area.X, y, area.W, descH});
    y += descH + gap;
  }
  if (DifficultyList && DifficultyList->IsVisible())
  {
    placeRow(DifficultySectionLabel, DifficultyList,
             DifficultyList->GetPreferredHeight());
  }
  if (WorldForm)
  {
    const int gridH = WorldForm->MeasureBasicGridHeight(area, spec);
    WorldForm->LayoutBasicGrid({area.X, y, area.W, gridH}, spec);
    y += gridH;
  }
  if (PackErrorLabel && PackErrorLabel->IsVisible())
  {
    y += gap;
    const int errH = PackErrorLabel->GetPreferredHeight();
    PackErrorLabel->SetBounds({area.X, y, area.W, errH});
  }
}

int UNewWorldScreen::MeasureWorldgenPageHeight(const GuiRect &area) const
{
  if (!WorldForm || area.W <= 0)
  {
    return 0;
  }
  return WorldForm->MeasureAdvancedGridHeight(
      area, BuildWorldGridSpec(GetMetrics(), area.W));
}

void UNewWorldScreen::LayoutWorldgenPage(const GuiRect &area) const
{
  if (!WorldForm || area.W <= 0)
  {
    return;
  }
  WorldForm->LayoutAdvancedGrid(area, BuildWorldGridSpec(GetMetrics(), area.W));
}

int UNewWorldScreen::MeasureViewPacksPageHeight(const GuiRect &area) const
{
  if (area.W <= 0)
  {
    return 0;
  }
  const GuiTheme *theme = GetMetrics().Theme;
  const int gap = Scaled(12);
  const int labelH = theme ? theme->TabBarHeight : 28;
  int height = 0;
  if (ViewForm)
  {
    height += labelH + ViewForm->MeasureHeight(area) + gap;
  }
  if (PackForm)
  {
    height += labelH + PackForm->MeasureHeight(area);
  }
  return height;
}

void UNewWorldScreen::LayoutViewPacksPage(const GuiRect &area) const
{
  if (area.W <= 0)
  {
    return;
  }
  const GuiTheme *theme = GetMetrics().Theme;
  const int gap = Scaled(12);
  const int labelH = theme ? theme->TabBarHeight : 28;
  int y = area.Y;
  if (ViewForm)
  {
    if (ViewSectionLabel)
    {
      ViewSectionLabel->SetBounds({area.X, y, area.W, labelH});
      y += labelH;
    }
    const int viewH = ViewForm->MeasureHeight(area);
    if (ViewPanel)
    {
      ViewPanel->SetBounds({area.X, y, area.W, viewH});
    }
    ViewForm->Layout({area.X, y, area.W, viewH});
    y += viewH + gap;
  }
  if (PackForm)
  {
    if (PackSectionLabel)
    {
      PackSectionLabel->SetBounds({area.X, y, area.W, labelH});
      y += labelH;
    }
    const int packH = PackForm->MeasureHeight(area);
    if (PackPanel)
    {
      PackPanel->SetBounds({area.X, y, area.W, packH});
    }
    PackForm->Layout({area.X, y, area.W, packH});
  }
}

} // namespace cutum
