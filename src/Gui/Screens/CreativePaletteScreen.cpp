#include "Gui/Screens/CreativePaletteScreen.h"
#include "Content/ContentTypeRegistry.h"
#include "Content/IUContentCatalog.h"
#include "Game/Inventory/SlotInteraction.h"
#include "Game/ModePolicy.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Interfaces/IUGuiIconSource.h"
#include "Gui/Interfaces/IUPaletteSession.h"
#include "Gui/Layout/DockedOverlayLayout.h"
#include "Gui/Layout/GuiLayout.h"
#include "Gui/Layout/PlayerWindowLayout.h"
#include "Gui/Preview/ContentPreviewDock.h"
#include "Gui/Preview/ContentPreviewRenderer.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiScrollView.h"
#include "Gui/Widgets/GuiSlot.h"
#include "Gui/Widgets/GuiTabBar.h"
#include "Gui/Widgets/GuiTextInput.h"
#include <algorithm>
#include <new>

namespace cutum
{

UCreativePaletteScreen::UCreativePaletteScreen(
    IUContentCatalog *catalog, IUPaletteSession *session,
    IUGuiIconSource *icons, UContentPreviewRenderer *previewRenderer)
    : Catalog(catalog), Session(session), Icons(icons),
      PreviewRenderer(previewRenderer)
{
}

UCreativePaletteScreen::~UCreativePaletteScreen() = default;

bool UCreativePaletteScreen::PickHotbarStrip(int x, int y,
                                             SlotAddress &out) const
{
  if (!Visible)
  {
    return false;
  }
  for (size_t i = 0; i < HotbarStripSlots.size(); ++i)
  {
    const UGuiSlot *slot = HotbarStripSlots[i];
    if (!slot || !slot->IsVisible() || !slot->GetBounds().Contains(x, y))
    {
      continue;
    }
    out = SlotAddress{};
    out.surface = SlotSurface::Hotbar;
    out.bar = 0;
    out.slot = i;
    return true;
  }
  return false;
}

bool UCreativePaletteScreen::PickSlot(int x, int y, SlotAddress &out) const
{
  if (PickHotbarStrip(x, y, out))
  {
    return true;
  }
  return PickGridSlot(x, y, out);
}

void UCreativePaletteScreen::SetVisible(bool visible)
{
  if (!visible && SearchInput)
  {
    SearchInput->SetFocused(false);
  }
  if (visible)
  {
    RefreshListingPolicy();
  }
  Visible = visible;
  if (Root)
  {
    Root->SetVisible(visible);
  }
  if (!visible && !Hosted)
  {
    SelectedEntryId.clear();
    if (PreviewDock)
    {
      PreviewDock->ClearSelection();
    }
  }
  else
  {
    RelayoutPanel();
  }
}

void UCreativePaletteScreen::SetCatalogAllowed(bool allowed)
{
  CatalogAllowed = allowed;
  if (!CatalogAllowed)
  {
    Listing = PaletteListing::Backpack;
    Built = false;
  }
  if (CatalogButton)
  {
    CatalogButton->SetVisible(CatalogAllowed);
  }
}

void UCreativePaletteScreen::SetListingBackpack(bool backpack)
{
  if (backpack)
  {
    Listing = PaletteListing::Backpack;
  }
  else if (CatalogAllowed)
  {
    Listing = PaletteListing::Catalog;
  }
  Built = false;
  RelayoutPanel();
}

void UCreativePaletteScreen::RefreshListingPolicy()
{
  const bool creative =
      Session && Session->GetInventoryMode() == InventoryMode::Creative;
  SetCatalogAllowed(creative);
}

InventoryMode UCreativePaletteScreen::CurrentListingMode() const
{
  return Listing == PaletteListing::Backpack ? InventoryMode::Owned
                                             : InventoryMode::Creative;
}

void UCreativePaletteScreen::Toggle() { SetVisible(!Visible); }

void UCreativePaletteScreen::ApplyMainTab(int tab)
{
  switch (tab)
  {
  case 0:
    Kind = ContentKind::Block;
    break;
  case 1:
    Kind = ContentKind::Object;
    break;
  case 2:
    Kind = ContentKind::UCreature;
    break;
  case 3:
    Kind = ContentKind::Skin;
    break;
  default:
    Kind = ContentKind::Item;
    break;
  }
  if (MainTabs)
  {
    MainTabs->SetActiveTab(tab);
  }
  ActiveTypeId.clear();
  SelectedEntryId.clear();
  TypeTabsCacheValid = false;
  if (PreviewDock)
  {
    PreviewDock->ClearSelection();
  }
  Built = false;
  RelayoutPanel();
}

void UCreativePaletteScreen::OpenWithMainTab(int tab)
{
  SetListingBackpack(false);
  ApplyMainTab(tab);
  SetVisible(true);
}

int UCreativePaletteScreen::GetActiveMainTab() const
{
  if (MainTabs)
  {
    return MainTabs->GetActiveTab();
  }
  switch (Kind)
  {
  case ContentKind::Block:
    return 0;
  case ContentKind::Object:
    return 1;
  case ContentKind::UCreature:
    return 2;
  case ContentKind::Skin:
    return 3;
  case ContentKind::Item:
  default:
    return 4;
  }
}

bool UCreativePaletteScreen::IsSearchFocused() const
{
  return SearchInput && SearchInput->IsFocused();
}

bool UCreativePaletteScreen::RouteTextKey(const GuiKeyEvent &event)
{
  return IsSearchFocused() ? SearchInput->OnKey(event) : false;
}

bool UCreativePaletteScreen::RouteTextChar(const GuiCharEvent &event)
{
  return IsSearchFocused() ? SearchInput->OnChar(event) : false;
}

void UCreativePaletteScreen::SetSearchQuery(const std::string &query)
{
  if (SearchInput)
  {
    SearchInput->SetText(query);
    Built = false;
  }
}

const std::string &UCreativePaletteScreen::GetSearchQuery() const
{
  static const std::string kEmpty;
  return SearchInput ? SearchInput->GetText() : kEmpty;
}

void UCreativePaletteScreen::Build(UGuiContext &ctx)
{
  const auto &theme = ctx.GetTheme();
  auto root = std::make_unique<UGuiPanel>(&theme);
  root->SetDrawBackground(false);
  root->SetClipChildren(false);
  root->SetVisible(Visible);
  root->ReserveChildren(Session ? 17 : 6);

  auto panel = std::make_unique<UGuiPanel>(&theme);
  auto *nextPanel = panel.get();
  panel->SetDrawBackground(true);
  panel->SetZOrder(10);
  panel->ReserveChildren(6);

  auto mainTabs = std::make_unique<UGuiTabBar>(&theme);
  auto *nextMainTabs = mainTabs.get();
  mainTabs->SetTabs(
      {Tr("Blocks"), Tr("Objects"), Tr("Creatures"), Tr("Skins"), Tr("Items")});
  mainTabs->SetActiveTab(GetActiveMainTab());
  mainTabs->SetOnTabChanged([this](int tab) { ApplyMainTab(tab); });

  auto tooltip = std::make_unique<UGuiLabel>(&theme, "");
  auto *nextTooltip = tooltip.get();
  tooltip->SetVisible(false);
  panel->AddChild(std::move(tooltip));

  auto usageHint = std::make_unique<UGuiLabel>(
      &theme, Tr("Catalog templates | Picked items: Backpack | Click: assign | "
                 "1-0: hand"));
  auto *nextUsageHint = usageHint.get();
  usageHint->SetUseSecondaryColor(true);
  usageHint->SetVisible(false);
  panel->AddChild(std::move(usageHint));

  auto stripLabel =
      std::make_unique<UGuiLabel>(&theme, Tr("Hotbar (drop here)"));
  auto *nextStripLabel = stripLabel.get();
  stripLabel->SetUseSecondaryColor(true);
  stripLabel->SetZOrder(49);
  root->AddChild(std::move(stripLabel));

  auto catalogBtn = std::make_unique<UGuiButton>(&theme, Tr("Catalog"));
  auto *nextCatalogButton = catalogBtn.get();
  catalogBtn->SetOnClick([this] { SetListingBackpack(false); });
  root->AddChild(std::move(catalogBtn));

  auto bagBtn = std::make_unique<UGuiButton>(&theme, Tr("Backpack"));
  auto *nextBackpackButton = bagBtn.get();
  bagBtn->SetOnClick(
      [this]
      {
        if (Session)
          Session->OpenPlayerWindow(0);
      });
  root->AddChild(std::move(bagBtn));

  panel->AddChild(std::move(mainTabs));
  root->AddChild(std::move(panel));
  auto &searchChild = nextPanel->GetChildrenMutable().emplace_back();
  auto &tabChild = nextPanel->GetChildrenMutable().emplace_back();
  auto &scrollChild = nextPanel->GetChildrenMutable().emplace_back();

  auto navigation = std::make_unique<UGuiTabBar>(&theme);
  auto *nextPlayerTabs = navigation.get();
  navigation->SetTabs({Tr("Backpack"), Tr("Equipment"), Tr("Status"),
                       Tr("Appearance"), Tr("Catalog")});
  navigation->SetActiveTab(4);
  navigation->SetOnTabChanged(
      [this](int section)
      {
        if (section != 4 && Session)
          Session->OpenPlayerWindow(section);
      });
  root->AddChild(std::move(navigation));
  auto &dockChild = root->GetChildrenMutable().emplace_back();

  std::array<UGuiSlot *, 10> nextStripSlots{};
  auto *nextStripDivider =
      Session ? BuildHotbarStrip(*root, theme, nextStripSlots) : nullptr;

  if (Root)
  {
    // Keep the published widgets and their live interaction state.
    const auto transfer = [](UGuiWidget &owner, const UGuiWidget *widget,
                             std::unique_ptr<UGuiWidget> &target)
    {
      auto &children = owner.GetChildrenMutable();
      const auto position = std::find_if(
          children.begin(), children.end(),
          [widget](const auto &child) { return child.get() == widget; });
      target = std::move(*position);
    };
    transfer(*Panel, SearchInput, searchChild);
    transfer(*Panel, SubTabs, tabChild);
    transfer(*Panel, Scroll, scrollChild);
    transfer(*RootShell, PreviewDock->GetPanel(), dockChild);
  }
  else
  {
    auto search = std::make_unique<UGuiTextInput>(&theme);
    search->SetClipboard(ctx.GetClipboard());
    search->SetPlaceholder(Tr("Search..."));
    search->SetOnEdited([this] { Built = false; });
    auto subTabs = std::make_unique<UGuiTabBar>(&theme);
    subTabs->SetOnTabChanged([this](int tab) { SelectTypeTab(tab); });
    auto scroll = std::make_unique<UGuiScrollView>(&theme);
    scroll->SetAfterScrollLayout(
        [this](UGuiScrollView &) { LayoutGridInScroll(); });
    auto dock = std::make_unique<UContentPreviewDock>(&theme, PreviewRenderer);
    const auto types =
        Catalog ? Catalog->GetTypeIds(Kind) : std::vector<std::string>{};
    std::string initialType = types.empty() ? "misc" : types.front();
    SearchInput = search.get();
    SubTabs = subTabs.get();
    Scroll = scroll.get();
    searchChild = std::move(search);
    tabChild = std::move(subTabs);
    scrollChild = std::move(scroll);
    dockChild = dock->ReleasePanel();
    PreviewDock = std::move(dock);
    ActiveTypeId.swap(initialType);
  }

  Theme = &theme;
  Renderer = &ctx.GetRenderer();
  RootShell = root.get();
  Panel = nextPanel;
  MainTabs = nextMainTabs;
  PlayerTabs = nextPlayerTabs;
  TooltipLabel = nextTooltip;
  UsageHintLabel = nextUsageHint;
  CatalogButton = nextCatalogButton;
  BackpackButton = nextBackpackButton;
  HotbarStripLabel = nextStripLabel;
  HotbarStripDivider = nextStripDivider;
  HotbarStripSlots = nextStripSlots;
  Root = std::move(root);
  RelayoutPanel();
}

void UCreativePaletteScreen::OnViewportChanged(int width, int height)
{
  UGuiScreenBase::OnViewportChanged(width, height);
  RelayoutPanel();
}

void UCreativePaletteScreen::RelayoutOnMetricsChange()
{
  RelayoutPanel();
}

void UCreativePaletteScreen::RelayoutPanel()
{
  if (!Panel || !Theme)
  {
    return;
  }
  GuiRect panelRect;
  if (Hosted)
  {
    const auto shared =
        PlayerWindowLayout::Compute(ViewportW, ViewportH, Metrics,
                                    GetContentOffsetX(), GetContentOffsetY());
    RootShell->SetBounds(
        {GetContentOffsetX(), GetContentOffsetY(), ViewportW, ViewportH});
    PlayerTabs->SetVisible(false);
    CatalogButton->SetVisible(false);
    BackpackButton->SetVisible(false);
    HotbarStripLabel->SetVisible(false);
    if (HotbarStripDivider)
      HotbarStripDivider->SetVisible(false);
    if (HotbarStripDivider)
      for (auto *slot : HotbarStripSlots)
        slot->SetVisible(false);
    panelRect = shared.Content;
    Panel->SetBounds(panelRect);
    if (PreviewDock)
      PreviewDock->Relayout(shared.Preview);
  }
  else
  {
    DockedLayout layout =
        DockedOverlayLayout::Compute(ViewportW, ViewportH, GetContentOffsetX(),
                                     GetContentOffsetY(), 70, 28, *Theme);
    const int slotSize = Theme->HotbarSlotSize;
    const int stripLabelH =
        HotbarStripLabel ? HotbarStripLabel->GetPreferredHeight()
                         : (Theme->FontSizeBody + Theme->Padding);
    const int hotbarReserve =
        slotSize + Theme->HotbarMarginBottom + stripLabelH + Theme->Padding * 2;
    const int maxPanelH =
        std::max(Scaled(120), ViewportH - hotbarReserve - ViewportH / 12);
    if (layout.main.H > maxPanelH)
    {
      const int shrink = layout.main.H - maxPanelH;
      layout.main.H = maxPanelH;
      layout.main.Y += shrink / 2;
      layout.preview.H = maxPanelH;
      layout.preview.Y = layout.main.Y;
    }
    const int maxBottom = GetContentOffsetY() + ViewportH - hotbarReserve;
    if (layout.main.Y + layout.main.H > maxBottom)
    {
      layout.main.Y = maxBottom - layout.main.H;
      layout.preview.Y = layout.main.Y;
    }
    if (RootShell)
    {
      RootShell->SetBounds(
          {GetContentOffsetX(), GetContentOffsetY(), ViewportW, ViewportH});
    }
    const int navH = Theme->TabBarHeight + Theme->Padding;
    if (PlayerTabs)
    {
      PlayerTabs->SetBounds(
          {layout.main.X, layout.main.Y, layout.main.W, Theme->TabBarHeight});
      PlayerTabs->SetVisible(true);
      PlayerTabs->SetActiveTab(4);
    }
    layout.main.Y += navH;
    layout.main.H = std::max(Scaled(120), layout.main.H - navH);
    Panel->SetBounds(layout.main);
    const int modeW = Scaled(108);
    const int modeGap = Scaled(6);
    const int modeBtnH = std::max(Scaled(34), Theme->MenuButtonHeight);
    panelRect = layout.main;
    panelRect.X += modeW;
    panelRect.W = std::max(Scaled(160), panelRect.W - modeW);
    Panel->SetBounds(panelRect);
    if (CatalogButton)
    {
      CatalogButton->SetVisible(CatalogAllowed);
      CatalogButton->SetBounds(
          {panelRect.X - modeW, panelRect.Y, modeW - modeGap, modeBtnH});
    }
    if (BackpackButton)
    {
      BackpackButton->SetVisible(true);
      BackpackButton->SetBounds({panelRect.X - modeW,
                                 panelRect.Y + modeBtnH + modeGap,
                                 modeW - modeGap, modeBtnH});
    }
    if (PreviewDock)
    {
      PreviewDock->Relayout(layout.preview);
    }
  }
  const int panelX = panelRect.X;
  const int panelY = panelRect.Y;
  const int panelW = panelRect.W;
  const int panelH = panelRect.H;

  const int pad = Theme->Padding;
  const int tabH = Theme->TabBarHeight;
  const int searchH = std::max(Scaled(26), Theme->FontSizeBody + pad * 2);
  int curY = panelY + pad;
  if (MainTabs)
  {
    MainTabs->SetBounds({panelX + pad, curY, panelW - pad * 2, tabH});
  }
  curY += tabH + pad;
  if (SearchInput)
  {
    SearchInput->SetBounds({panelX + pad, curY, panelW - pad * 2, searchH});
  }
  curY += searchH + pad;
  if (SubTabs)
  {
    SubTabs->SetBounds({panelX + pad, curY, panelW - pad * 2, tabH});
  }
  curY += tabH + pad / 2;
  const bool showHint = panelW >= Scaled(650);
  const int hintH =
      showHint && UsageHintLabel ? UsageHintLabel->GetPreferredHeight() : 0;
  if (UsageHintLabel)
  {
    UsageHintLabel->SetVisible(showHint);
    UsageHintLabel->SetBounds({panelX + pad, curY, panelW - pad * 2, hintH});
  }
  if (Scroll)
  {
    const int scrollTop = curY + hintH + pad / 2;
    const int scrollH = std::max(0, panelH - (scrollTop - panelY) - pad);
    Scroll->SetBounds({panelX + pad, scrollTop, panelW - pad * 2, scrollH});
    if (Built)
    {
      Scroll->LayoutContent();
    }
  }
  LayoutHotbarStrip();
}

UGuiPanel *UCreativePaletteScreen::BuildHotbarStrip(
    UGuiPanel &root, const GuiTheme &theme, std::array<UGuiSlot *, 10> &slots)
{
  for (size_t i = 0; i < slots.size(); ++i)
  {
    auto slot = std::make_unique<UGuiSlot>(&theme);
    slot->SetOnClick(
        [this, i]
        {
          if (!Session->ApplyPendingAssignment(0, i))
            Session->SelectSlot(0, i);
        });
    slot->SetOnBeginDrag(
        [this, i]
        {
          const auto entry = Session->GetHotbarEntryRef(0, i);
          if (!entry.empty)
          {
            SlotAddress address;
            address.surface = SlotSurface::Hotbar;
            address.slot = i;
            Session->BeginDragFromSlot(address, entry);
          }
        });
    slot->SetCornerHint(std::to_string((i + 1) % 10));
    slot->SetZOrder(50);
    slots[i] = static_cast<UGuiSlot *>(root.AddChild(std::move(slot)));
  }
  auto divider = std::make_unique<UGuiPanel>(&theme);
  divider->SetDrawBackground(true);
  divider->SetZOrder(49);
  return static_cast<UGuiPanel *>(root.AddChild(std::move(divider)));
}

void UCreativePaletteScreen::LayoutHotbarStrip()
{
  if (Hosted || !HotbarStripDivider || !Theme)
    return;
  HotbarStripLabel->SetVisible(true);
  const int slotSize = Theme->HotbarSlotSize;
  const int gap = Theme->HotbarSlotGap;
  const int sectionGap = gap * 3 + std::max(2, Theme->BorderThickness * 2);
  const int slotCount = static_cast<int>(HotbarStripSlots.size());
  const int totalW = slotCount * slotSize + std::max(0, slotCount - 1) * gap +
                     (slotCount > 5 ? sectionGap - gap : 0);
  const int startX = GetContentOffsetX() + (ViewportW - totalW) / 2;
  const int rowY =
      GetContentOffsetY() + ViewportH - Theme->HotbarMarginBottom - slotSize;
  if (HotbarStripLabel)
  {
    const int labelH = HotbarStripLabel->GetPreferredHeight();
    HotbarStripLabel->SetBounds(
        {startX, rowY - labelH - std::max(4, Theme->Padding / 2), totalW,
         labelH});
  }
  int x = startX;
  for (size_t i = 0; i < HotbarStripSlots.size(); ++i)
  {
    UGuiSlot *slot = HotbarStripSlots[i];
    if (slot)
    {
      slot->SetBounds({x, rowY, slotSize, slotSize});
      slot->SetVisible(true);
      x += slotSize;
      if (i + 1 < HotbarStripSlots.size())
      {
        x += (i == 4) ? sectionGap : gap;
      }
    }
  }
  if (HotbarStripDivider && HotbarStripSlots.size() > 5 &&
      HotbarStripSlots[4] && HotbarStripSlots[5])
  {
    const GuiRect left = HotbarStripSlots[4]->GetBounds();
    const GuiRect right = HotbarStripSlots[5]->GetBounds();
    const int mid = (left.X + left.W + right.X) / 2;
    const int divW = std::max(2, Theme->BorderThickness * 2);
    const int divH = slotSize * 3 / 4;
    HotbarStripDivider->SetVisible(true);
    HotbarStripDivider->SetBounds(
        {mid - divW / 2, rowY + (slotSize - divH) / 2, divW, divH});
  }
  else if (HotbarStripDivider)
  {
    HotbarStripDivider->SetVisible(false);
  }
}

void UCreativePaletteScreen::SyncHotbarStrip()
{
  if (Hosted || !HotbarStripDivider)
    return;

  auto primary = Session->GetBarSlots(0);
  std::array<GLuint, 10> textures{};
  if (Icons)
    for (size_t i = 0; i < primary.size(); ++i)
      textures[i] = Icons->GetEntryIcon(primary[i].entryKind, primary[i].Id);
  for (size_t i = 0; i < HotbarStripSlots.size() && i < primary.size(); ++i)
  {
    UGuiSlot *slot = HotbarStripSlots[i];
    if (!slot)
    {
      continue;
    }
    slot->SetSelected(primary[i].selected);
    slot->SwapLabel(primary[i].label);
    slot->SwapCountHint(primary[i].CountLabel);
    slot->SetIconTexture(textures[i]);
    slot->SetWearProgress(primary[i].entryKind == InventoryEntryKind::Item
                              ? primary[i].wear
                              : 0.f);
    slot->SetBroken(primary[i].entryKind == InventoryEntryKind::Item &&
                    primary[i].broken);
  }
}

void UCreativePaletteScreen::SetPointerPosition(int x, int y)
{
  PointerX = x;
  PointerY = y;
}

void UCreativePaletteScreen::SetPointerPressed(bool pressed)
{
  if (!pressed)
  {
    HoldTimer = 0.0;
    HoldSlotIndex = -1;
  }
  PointerPressed = pressed;
}

void UCreativePaletteScreen::SyncTypeTabs()
{
  if (!SubTabs || !Catalog || !Session)
    return;
  const InventoryMode mode = CurrentListingMode();
  const size_t signature =
      mode == InventoryMode::Owned ? Session->GetInventorySignature() : 0;
  if (TypeTabsCacheValid && TypeTabSignature == signature &&
      TypeTabKind == Kind && TypeTabMode == mode)
    return;

  auto types = Catalog->GetTypeIds(Kind);
  std::vector<std::string> labels;
  std::vector<bool> enabled;
  labels.reserve(types.size());
  enabled.reserve(types.size());
  for (const std::string &id : types)
  {
    labels.push_back(Catalog->GetTypeDisplayName(id));
    enabled.push_back(Session->HasEntries(Kind, id, mode));
  }
  if (labels.empty())
  {
    labels.push_back(Tr("Misc"));
    enabled.push_back(true);
  }

  const auto current = std::find(types.begin(), types.end(), ActiveTypeId);
  const int previous =
      current == types.end() ? 0 : static_cast<int>(current - types.begin());
  const int active = NearestEnabledIndex(previous, enabled);
  std::string nextType =
      active >= 0 && static_cast<size_t>(active) < types.size() &&
              enabled[static_cast<size_t>(active)]
          ? types[static_cast<size_t>(active)]
          : std::string{};
  const bool changed = ActiveTypeId != nextType ||
                       (mode == InventoryMode::Owned && TypeTabsCacheValid &&
                        signature != TypeTabSignature);

  SubTabs->SetTabs(std::move(labels), std::move(enabled));
  SubTabs->SetActiveTab(std::max(0, active));
  TypeTabTypes.swap(types);
  ActiveTypeId.swap(nextType);
  TypeTabSignature = signature;
  TypeTabKind = Kind;
  TypeTabMode = mode;
  TypeTabsCacheValid = true;
  if (changed)
    Built = false;
}

void UCreativePaletteScreen::SelectTypeTab(int tab)
{
  const auto index = static_cast<size_t>(tab);
  if (index >= TypeTabTypes.size())
    return;
  try
  {
    auto next = TypeTabTypes[index];
    PreviewDock->ClearSelection();
    ActiveTypeId.swap(next);
    SelectedEntryId.clear();
    if (SearchInput && !SearchInput->GetText().empty())
      SearchInput->SetText("");
    Built = false;
  }
  catch (const std::bad_alloc &)
  {
    const auto previous =
        std::find(TypeTabTypes.begin(), TypeTabTypes.end(), ActiveTypeId);
    SubTabs->SetActiveTab(
        previous == TypeTabTypes.end()
            ? 0
            : static_cast<int>(previous - TypeTabTypes.begin()));
  }
}

void UCreativePaletteScreen::RenderPreview()
{
  if (PreviewDock)
  {
    PreviewDock->RenderIfDirty();
  }
}

std::string UCreativePaletteScreen::GetSectionStateKey() const
{
  return std::to_string(int(Kind)) + "|" + ActiveTypeId + "|" +
         SelectedEntryId + "|" + (SearchInput ? SearchInput->GetText() : "") +
         "|" + std::to_string(Scroll->GetScrollY()) + "|" +
         (PreviewDock ? PreviewDock->GetViewStateKey() : "");
}

GuiRect UCreativePaletteScreen::GetPreviewBounds() const
{
  return PreviewDock ? PreviewDock->GetViewportBounds() : GuiRect{};
}

} // namespace cutum
