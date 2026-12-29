#include "Gui/Screens/WorldGenPaletteScreen.h"

#include "Core/Memory/CallbackStorageSource.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Interfaces/IUGuiIconSource.h"
#include "Gui/Interfaces/IUWorldGenPaletteViewModel.h"
#include "Gui/Layout/GuiTooltipLayout.h"
#include "Gui/Preview/ContentPreviewDock.h"
#include "Gui/Preview/ContentPreviewRenderer.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiScrollView.h"
#include "Gui/Widgets/GuiSlot.h"
#include "Gui/Widgets/GuiTabBar.h"
#include "WorldGen/Core/WorldGenSets.h"
#include <algorithm>
#include <climits>
#include <iterator>
#include <new>
#include <string_view>

namespace cutum
{

namespace
{

const char *kObjectPoolLabels[] = {"Vegetation", "Ground cover", "Decoration",
                                   "Structures"};
const char *kTerrainSlots[] = {"surface", "subsurface", "stone", "water",
                               "lava"};
const char *kOreSlots[] = {"ore_coal", "ore_iron"};
constexpr int kPickerZOrder = 100;
constexpr std::string_view kAddObjectLabel = "+ Add object";
constexpr std::string_view kChangeBlockLabel = "Change block";
constexpr std::string_view kToggleOreLabel = "Toggle enabled";

} // namespace

struct UWorldGenPaletteScreen::SlotAction
{
  UWorldGenPaletteScreen *owner;
  const GridSlot *Slot;
  void operator()() const { owner->ActivateSlot(*Slot); }
};

struct UWorldGenPaletteScreen::GridLayoutAction
{
  UWorldGenPaletteScreen *owner;
  void operator()(UGuiScrollView &view) const { owner->LayoutIconGrid(view); }
};

template <void (UWorldGenPaletteScreen::*Action)()>
struct UWorldGenPaletteScreen::ButtonAction
{
  UWorldGenPaletteScreen *owner;
  void operator()() const { (owner->*Action)(); }
};

struct UWorldGenPaletteScreen::TabAction
{
  enum class Bar
  {
    Main,
    Pool,
    Section
  };
  UWorldGenPaletteScreen *owner;
  Bar bar;

  void operator()(int tab) const
  {
    switch (bar)
    {
    case Bar::Main:
      owner->MainTabs->SetActiveTab(owner->ActiveTab);
      owner->RequestedTab = tab;
      break;
    case Bar::Pool:
      owner->ObjectPoolTabs->SetActiveTab(owner->ObjectPoolTab);
      owner->RequestedPoolTab = tab;
      owner->RequestedSectionTab = 0;
      break;
    case Bar::Section:
      owner->SectionTabs->SetActiveTab(owner->SectionTab);
      owner->RequestedPoolTab = owner->ObjectPoolTab;
      owner->RequestedSectionTab = tab;
      break;
    }
    owner->ContentDirty = true;
  }
};

class UWorldGenPaletteScreen::GridSlot final : public UGuiSlot
{
public:
  GridSlot(UWorldGenPaletteScreen &screen, bool picker, ContentKind kind,
           std::string id, std::string tooltip, std::string terrainSlot = {})
      : UGuiSlot(screen.Theme), PickerRow(picker), Kind(kind),
        Id(std::move(id)), Tooltip(std::move(tooltip)),
        TerrainSlot(std::move(terrainSlot))
  {
    SetOnClick(SlotAction{&screen, this});
  }

  const bool PickerRow;
  const ContentKind Kind;
  const std::string Id;
  std::string Tooltip;
  const std::string TerrainSlot;
};

void UWorldGenPaletteScreen::Build(UGuiContext &ctx)
{
  if (PointerPressed)
    return;
  const auto *theme = &ctx.GetTheme();
  auto rootShell = std::make_unique<UGuiPanel>(theme);
  rootShell->SetDrawBackground(false);
  rootShell->SetClipChildren(false);
  auto panel = std::make_unique<UGuiPanel>(theme);
  panel->SetDrawBackground(true);
  panel->SetZOrder(10);
  auto banner = std::make_unique<UGuiLabel>(
      theme, "Changes apply to newly generated chunks only.");

  auto mainTabs = std::make_unique<UGuiTabBar>(theme);
  mainTabs->SetTabs({"Objects", "Terrain", "Ores"});
  mainTabs->SetActiveTab(ActiveTab);
  mainTabs->SetOnTabChanged(TabAction{this, TabAction::Bar::Main});

  auto poolTabs = std::make_unique<UGuiTabBar>(theme);
  poolTabs->SetTabs({kObjectPoolLabels[0], kObjectPoolLabels[1],
                     kObjectPoolLabels[2], kObjectPoolLabels[3]});
  poolTabs->SetActiveTab(ObjectPoolTab);
  poolTabs->SetOnTabChanged(TabAction{this, TabAction::Bar::Pool});

  auto sectionTabs = std::make_unique<UGuiTabBar>(theme);
  sectionTabs->SetOnTabChanged(TabAction{this, TabAction::Bar::Section});

  const GridLayoutAction layoutGrid{this};
  auto scroll = std::make_unique<UGuiScrollView>(theme);
  scroll->SetAfterScrollLayout(layoutGrid);

  auto primary =
      std::make_unique<UGuiButton>(theme, std::string(kAddObjectLabel));
  primary->ReserveLabel(std::max(
      {kAddObjectLabel.size(), kChangeBlockLabel.size(),
       kToggleOreLabel.size()}));
  primary->SetOnClick(
      ButtonAction<&UWorldGenPaletteScreen::ActivatePrimaryAction>{this});

  auto resetBtn =
      std::make_unique<UGuiButton>(theme, "Reset section to defaults");
  resetBtn->SetOnClick(
      ButtonAction<&UWorldGenPaletteScreen::OnResetSection>{this});

  auto tooltip = std::make_unique<UGuiLabel>(theme, "");
  tooltip->SetVisible(false);

  auto pickerPanel = std::make_unique<UGuiPanel>(theme);
  pickerPanel->SetDrawBackground(true);
  pickerPanel->SetVisible(false);
  pickerPanel->SetZOrder(kPickerZOrder);
  auto pickerTitle = std::make_unique<UGuiLabel>(theme, "Pick item");
  auto pickerClose = std::make_unique<UGuiButton>(theme, "Close");
  pickerClose->SetOnClick(
      ButtonAction<&UWorldGenPaletteScreen::ClosePicker>{this});
  auto pickerScroll = std::make_unique<UGuiScrollView>(theme);
  pickerScroll->SetAfterScrollLayout(layoutGrid);
  auto preview = std::make_unique<UContentPreviewDock>(theme, PreviewRenderer);

  pickerPanel->ReserveChildren(3);
  panel->ReserveChildren(9);
  rootShell->ReserveChildren(2);
  auto *const titleAlias = pickerTitle.get();
  auto *const closeAlias = pickerClose.get();
  auto *const pickerScrollAlias = pickerScroll.get();
  auto *const bannerAlias = banner.get();
  auto *const mainAlias = mainTabs.get();
  auto *const poolAlias = poolTabs.get();
  auto *const sectionAlias = sectionTabs.get();
  auto *const scrollAlias = scroll.get();
  auto *const primaryAlias = primary.get();
  auto *const resetAlias = resetBtn.get();
  auto *const tooltipAlias = tooltip.get();
  auto *const pickerAlias = pickerPanel.get();
  auto *const panelAlias = panel.get();
  pickerPanel->AddChild(std::move(pickerTitle));
  pickerPanel->AddChild(std::move(pickerClose));
  pickerPanel->AddChild(std::move(pickerScroll));
  panel->AddChild(std::move(banner));
  panel->AddChild(std::move(mainTabs));
  panel->AddChild(std::move(poolTabs));
  panel->AddChild(std::move(sectionTabs));
  panel->AddChild(std::move(scroll));
  panel->AddChild(std::move(primary));
  panel->AddChild(std::move(resetBtn));
  panel->AddChild(std::move(tooltip));
  panel->AddChild(std::move(pickerPanel));
  rootShell->AddChild(std::move(panel));
  rootShell->AddChild(preview->ReleasePanel());
  PickerTitleLabel = titleAlias;
  PickerCloseButton = closeAlias;
  PickerScroll = pickerScrollAlias;
  BannerLabel = bannerAlias;
  MainTabs = mainAlias;
  ObjectPoolTabs = poolAlias;
  SectionTabs = sectionAlias;
  ContentScroll = scrollAlias;
  PrimaryButton = primaryAlias;
  ResetButton = resetAlias;
  TooltipLabel = tooltipAlias;
  PickerPanel = pickerAlias;
  Panel = panelAlias;
  Theme = theme;
  Renderer = &ctx.GetRenderer();
  RootShell = rootShell.get();
  PreviewDock = std::move(preview);
  Root = std::move(rootShell);
  Built = true;
  ContentDirty = true;
  PreviewDirty = true;
  ClosePicker();
  Root->SetVisible(Visible);
  RelayoutPanel();
}

void UWorldGenPaletteScreen::ApplySlotSelection()
{
  for (const auto &child : ContentScroll->Content().GetChildren())
  {
    auto *slot = dynamic_cast<GridSlot *>(child.get());
    if (!slot)
      continue;
    const bool selected =
        ActiveTab == 1
            ? slot->TerrainSlot == SelectedTerrainSlot
            : (ActiveTab == 2
                   ? slot->Id == SelectedOreSlot
                   : (slot->Kind == SelectedKind && slot->Id == SelectedEntryId));
    slot->SetSelected(selected);
  }
}

void UWorldGenPaletteScreen::SyncPreviewDock()
{
  if (!PreviewDock)
  {
    return;
  }
  if (!HasPreviewPane())
  {
    PreviewDock->SetOnChange(nullptr);
    PreviewDock->ClearSelection();
    return;
  }
  if (ActiveTab == 1 && !SelectedTerrainSlot.empty())
  {
    const std::string previewBlock = EffectiveTerrainBlock(SelectedTerrainSlot);
    std::string title = SelectedTerrainSlot;
    const std::string stored = StoredTerrainBlock(SelectedTerrainSlot);
    if (!stored.empty())
    {
      title = SelectedTerrainSlot + ": " +
              DisplayNameForId(ContentKind::Block, stored,
                               CollectCatalogEntries(ContentKind::Block));
    }
    else if (!previewBlock.empty())
    {
      title = SelectedTerrainSlot + " (pack default)";
    }
    if (!previewBlock.empty())
    {
      PreviewDock->SetSelection(ContentKind::Block, previewBlock, title);
    }
    else
    {
      PreviewDock->ClearSelection();
    }
    PreviewDock->SetOnChange(
        ButtonAction<&UWorldGenPaletteScreen::OpenTerrainPicker>{this});
    return;
  }
  if (ActiveTab == 2 && !SelectedOreSlot.empty() && ViewModel &&
      ViewModel->HasWorld())
  {
    const std::string blockId = SelectedOreSlot;
    PreviewDock->SetSelection(
        ContentKind::Block, blockId,
        DisplayNameForId(ContentKind::Block, blockId,
                         CollectCatalogEntries(ContentKind::Block)));
    PreviewDock->SetOnChange(
        ButtonAction<&UWorldGenPaletteScreen::ToggleOre>{this},
        "Toggle enabled");
    return;
  }
  PreviewDock->SetOnChange(nullptr);
  if (!SelectedEntryId.empty() && PreviewRenderer &&
      PreviewRenderer->SupportsKind(SelectedKind))
  {
    PreviewDock->SetSelection(
        SelectedKind, SelectedEntryId,
        DisplayNameForId(SelectedKind, SelectedEntryId,
                         CollectCatalogEntries(SelectedKind)));
  }
  else
  {
    PreviewDock->ClearSelection();
  }
}

void UWorldGenPaletteScreen::UpdateTooltip()
{
  if (!TooltipLabel || !Theme)
  {
    return;
  }
  const std::string *text = nullptr;
  const bool pickerActive = PickerPanel && PickerPanel->IsVisible();
  UGuiScrollView *scroll = pickerActive ? PickerScroll : ContentScroll;
  if (scroll && scroll->GetBounds().Contains(PointerX, PointerY))
  {
    for (const auto &child : scroll->Content().GetChildren())
    {
      const auto *slot = dynamic_cast<const GridSlot *>(child.get());
      if (slot && slot->IsVisible() &&
          slot->GetBounds().Contains(PointerX, PointerY))
      {
        text = &slot->Tooltip;
        break;
      }
    }
  }

  if (!text || text->empty() || PointerX < 0 || PointerY < 0)
  {
    TooltipLabel->SetVisible(false);
    return;
  }

  const GuiRect viewport{GetContentOffsetX(), GetContentOffsetY(), ViewportW,
                         ViewportH};
  const int textW = MeasureTooltipTextWidth(*text, *Theme, Renderer);
  LayoutTooltipNearPointer(*TooltipLabel, *text, PointerX, PointerY, viewport,
                           *Theme, textW);
}

void UWorldGenPaletteScreen::LayoutIconGrid(UGuiScrollView &scroll)
{
  const auto &children = scroll.Content().GetChildren();
  const GuiRect rect = scroll.Content().GetBounds();
  const int slotSize = Theme->HotbarSlotSize;
  const int stride = std::max(1, slotSize + Theme->HotbarSlotGap);
  const int cols = std::max(1, (rect.W + Theme->HotbarSlotGap) / stride);
  int index = 0;
  for (const auto &child : children)
  {
    if (dynamic_cast<const GridSlot *>(child.get()))
    {
      child->SetBounds({rect.X + index % cols * stride,
                        rect.Y + index / cols * stride, slotSize, slotSize});
      ++index;
    }
    else
    {
      child->SetBounds({rect.X, rect.Y, rect.W, child->GetPreferredHeight()});
    }
  }
}

void UWorldGenPaletteScreen::RebuildMainContent()
{
  if (!ViewModel || !ViewModel->HasWorld())
  {
    ContentDirty = false;
    return;
  }

  std::vector<std::unique_ptr<UGuiWidget>> rows;
  std::vector<std::string> sectionKeys;
  std::vector<bool> sectionEnabled;
  int nextSection = RequestedSectionTab;
  auto *pool = ObjectPool(RequestedPoolTab);

  if (RequestedTab == 0 && pool)
  {
    sectionKeys.reserve(std::max<size_t>(1, pool->size()));
    for (const auto &section : *pool)
      sectionKeys.push_back(section.first);
    if (sectionKeys.empty())
      sectionKeys.push_back("default");
    std::sort(sectionKeys.begin(), sectionKeys.end());
    sectionEnabled.resize(sectionKeys.size(), true);
    if (nextSection >= static_cast<int>(sectionKeys.size()))
      nextSection = 0;
    const auto section = pool->find(sectionKeys[nextSection]);
    if (section != pool->end() && !section->second.Entries.empty())
    {
      const auto objects = CollectCatalogEntries(ContentKind::Object);
      const auto blocks = CollectCatalogEntries(ContentKind::Block);
      rows.reserve(section->second.Entries.size());
      for (const auto &entry : section->second.Entries)
      {
        const bool scatter = entry.Mode == ObjectFeatureRuleMode::ScatterBlocks;
        const auto kind = scatter ? ContentKind::Block : ContentKind::Object;
        const auto &id = scatter ? entry.Scatter.BlockName : entry.ObjectName;
        if (id.empty())
          continue;
        const auto label = DisplayNameForId(kind, id, scatter ? blocks : objects);
        auto tooltip = label + "\nw" + std::to_string(entry.Weight);
        if (entry.Spacing > 0)
          tooltip += " s" + std::to_string(entry.Spacing);
        auto row =
            std::make_unique<GridSlot>(*this, false, kind, id, std::move(tooltip));
        const GLuint icon = IconForEntry(kind, id);
        row->SetIconTexture(icon);
        if (!icon)
          row->SetLabel(label);
        rows.push_back(std::move(row));
      }
    }
  }
  else if (RequestedTab == 1)
  {
    const auto blocks = CollectCatalogEntries(ContentKind::Block);
    rows.reserve(std::size(kTerrainSlots));
    for (const char *name : kTerrainSlots)
    {
      const std::string terrainSlot = name;
      auto stored = StoredTerrainBlock(terrainSlot);
      const auto effective =
          stored.empty() ? EffectiveTerrainBlock(terrainSlot) : stored;
      const auto label = DisplayNameForId(ContentKind::Block, effective, blocks);
      auto tooltip = terrainSlot +
                     (stored.empty() ? "\n(pack default: " + label + ")"
                                     : "\n" + label);
      auto row = std::make_unique<GridSlot>(*this, false, ContentKind::Block,
                                            std::move(stored),
                                            std::move(tooltip), terrainSlot);
      row->SetIconTexture(IconForEntry(ContentKind::Block, effective));
      rows.push_back(std::move(row));
    }
  }
  else if (RequestedTab == 2)
  {
    const auto &ores = ViewModel->GetWorldGenSets().Ores;
    const auto blocks = CollectCatalogEntries(ContentKind::Block);
    rows.reserve(std::size(kOreSlots));
    for (const char *name : kOreSlots)
    {
      const std::string oreSlot = name;
      const auto it = ores.find(oreSlot);
      const bool enabled = it == ores.end() || it->second.Enabled;
      auto tooltip = oreSlot + "\n" +
                     DisplayNameForId(ContentKind::Block, oreSlot, blocks) +
                     "\n" + (enabled ? "Enabled" : "Disabled");
      auto row = std::make_unique<GridSlot>(*this, false, ContentKind::Block,
                                            oreSlot, std::move(tooltip));
      row->SetIconTexture(IconForEntry(ContentKind::Block, oreSlot));
      row->SetDimmed(!enabled);
      rows.push_back(std::move(row));
    }
  }

  if (rows.empty())
    rows.push_back(
        std::make_unique<UGuiLabel>(Theme, "No entries — click + Add object"));

  // Keep the default section available for edits. This is the last fallible
  // operation before publication, and a refused insertion leaves the pool intact.
  if (RequestedTab == 0 && pool && pool->empty())
    pool->try_emplace("default");

  if (RequestedTab != ActiveTab)
  {
    SelectedEntryId.clear();
    SelectedTerrainSlot.clear();
    SelectedOreSlot.clear();
    PreviewDirty = true;
  }
  if (RequestedTab != ActiveTab || RequestedPoolTab != ObjectPoolTab ||
      nextSection != SectionTab)
    ClosePicker();

  ActiveTab = RequestedTab;
  ObjectPoolTab = RequestedPoolTab;
  SectionTab = RequestedSectionTab = nextSection;
  MainTabs->SetActiveTab(ActiveTab);
  ObjectPoolTabs->SetActiveTab(ObjectPoolTab);
  SectionTabs->SetTabs(std::move(sectionKeys), std::move(sectionEnabled));
  SectionTabs->SetActiveTab(SectionTab);
  ContentScroll->Content().GetChildrenMutable().swap(rows);
  ContentScroll->SetScrollY(0);
  RelayoutPanel();
  ApplySlotSelection();
  ContentDirty = false;
}

void UWorldGenPaletteScreen::PublishPicker()
{
  if (RequestedPicker == PickerMode::None)
  {
    std::vector<std::unique_ptr<UGuiWidget>>().swap(
        PickerScroll->Content().GetChildrenMutable());
    PickerDirty = false;
    return;
  }

  auto target = RequestedTerrainSlot;
  const bool terrain = RequestedPicker == PickerMode::TerrainSlot;
  std::string title =
      terrain ? "Pick block for " + target : "Pick object to add";
  const auto kind = terrain ? ContentKind::Block : ContentKind::Object;
  std::vector<std::unique_ptr<UGuiWidget>> rows;
  auto entries = CollectCatalogEntries(kind);
  rows.reserve(std::max<size_t>(1, entries.size()));
  for (auto &entry : entries)
  {
    const auto icon = IconForEntry(kind, entry.Id);
    auto row = std::make_unique<GridSlot>(*this, true, kind, std::move(entry.Id),
                                          std::move(entry.displayName));
    row->SetIconTexture(icon);
    if (!icon)
      row->SetLabel(row->Tooltip);
    rows.push_back(std::move(row));
  }
  if (rows.empty())
    rows.push_back(std::make_unique<UGuiLabel>(Theme, "No items in catalog"));

  PickerTitleLabel->SwapText(title);
  PickerTerrainSlot.swap(target);
  Picker = RequestedPicker;
  PickerScroll->Content().GetChildrenMutable().swap(rows);
  PickerScroll->SetScrollY(0);
  PickerPanel->SetVisible(true);
  RelayoutPanel();
  PickerDirty = false;
}

void UWorldGenPaletteScreen::ActivateSlot(const GridSlot &row)
{
  if (!Visible)
    return;
  if (row.PickerRow)
  {
    if (Picker != PickerMode::None)
      OnPickerPick(row.Id);
    return;
  }
  try
  {
    const std::string empty;
    SelectEntry(row.Kind, row.Id, row.TerrainSlot,
                ActiveTab == 2 ? row.Id : empty);
  }
  catch (const std::bad_alloc &)
  {
    // A refused selection leaves the active row and preview in place.
  }
}

WorldGenPaletteGridStorage
UWorldGenPaletteScreen::InspectGridStorage() const noexcept
{
  WorldGenPaletteGridStorage out;
  if (!Built)
    return out;
  const auto measure = [&](const UGuiScrollView &view, bool picker)
  {
    StlSourceStorage storage;
    const auto &children = view.Content().GetChildren();
    storage.Buffer(children.capacity(), sizeof(children.front()));
    for (const auto &child : children)
    {
      if (!child)
      {
        storage.bytes.supported = false;
        continue;
      }
      if (const auto *row = dynamic_cast<const GridSlot *>(child.get()))
      {
        const auto source = InspectKnownOwnerCallback<SlotAction>(
            row->GetOnClick(), this, storage.bytes.supported);
        const auto *action = row->GetOnClick().target<SlotAction>();
        if (!source.supported || !action || action->Slot != row ||
            row->PickerRow != picker || row->GetTheme() != Theme ||
            row->GetOnActivate() || row->GetOnBeginDrag() ||
            !row->GetChildren().empty())
          storage.bytes.supported = false;
        storage.Add(sizeof(GridSlot));
        storage.Add(source.requests);
        storage.Text(row->Id);
        storage.Text(row->Tooltip);
        storage.Text(row->TerrainSlot);
        storage.Text(row->GetLabel());
        storage.Text(row->GetCornerHint());
        storage.Text(row->GetCountHint());
      }
      else if (const auto *hint = dynamic_cast<const UGuiLabel *>(child.get());
               hint && typeid(*hint) == typeid(UGuiLabel) &&
               hint->GetTheme() == Theme && hint->GetChildren().empty())
      {
        storage.Add(sizeof(UGuiLabel));
        storage.Text(hint->GetText());
      }
      else
        storage.bytes.supported = false;
      storage.Buffer(child->GetChildren().capacity(), sizeof(children.front()));
    }
    return storage.bytes;
  };
  const auto content = measure(*ContentScroll, false);
  const auto picker = measure(*PickerScroll, true);
  StlSourceStorage tabs, title;
  const auto &labels = SectionTabs->GetTabLabels();
  tabs.Buffer(labels.capacity(), sizeof(std::string));
  tabs.Buffer(SectionTabs->GetEnabledTabs().capacity() / CHAR_BIT, 1);
  for (const auto &label : labels)
    tabs.Text(label);
  title.Text(PickerTitleLabel->GetText());
  out.contentBytes = content.requested;
  out.pickerBytes = picker.requested;
  out.sectionTabBytes = tabs.bytes.requested;
  out.pickerTitleBytes = title.bytes.requested;
  out.supported = content.supported && picker.supported &&
                  tabs.bytes.supported && title.bytes.supported;
  return out;
}

WorldGenPaletteStorage UWorldGenPaletteScreen::InspectOwnedStorage(
    const UGuiContext &context, const IUWorldGenPaletteViewModel *viewModel,
    const IUContentCatalog *catalog, const IUGuiIconSource *icons,
    const UContentPreviewRenderer *preview) const noexcept
{
  WorldGenPaletteStorage out;
  out.present = true;
  out.visible = Visible;
  const auto *theme = &context.GetTheme();
  if (typeid(*this) != typeid(UWorldGenPaletteScreen) || !Built ||
      Context != &context || Theme != theme || Metrics.Theme != theme ||
      !Renderer || Renderer != context.GetRendererPtr() || !viewModel ||
      ViewModel != viewModel || !catalog || Catalog != catalog ||
      Icons != icons || PreviewRenderer != preview || !Root ||
      Root.get() != RootShell || typeid(*Root) != typeid(UGuiPanel) ||
      RootShell->GetTheme() != theme || Root->IsVisible() != Visible ||
      !PreviewDock)
    return out;

  const auto matches = [theme](const auto &child, const auto *alias)
  {
    using Widget = std::remove_cv_t<std::remove_pointer_t<decltype(alias)>>;
    return child && child.get() == alias && typeid(*child) == typeid(Widget) &&
           alias->GetTheme() == theme;
  };
  const auto &outer = Root->GetChildren();
  if (outer.size() != 2 || !matches(outer[0], Panel) || !outer[1])
    return out;
  const auto &main = Panel->GetChildren();
  if (main.size() != 9 || !matches(main[0], BannerLabel) ||
      !matches(main[1], MainTabs) || !matches(main[2], ObjectPoolTabs) ||
      !matches(main[3], SectionTabs) || !matches(main[4], ContentScroll) ||
      !matches(main[5], PrimaryButton) || !matches(main[6], ResetButton) ||
      !matches(main[7], TooltipLabel) || !matches(main[8], PickerPanel))
    return out;
  const auto &picker = PickerPanel->GetChildren();
  if (picker.size() != 3 || !matches(picker[0], PickerTitleLabel) ||
      !matches(picker[1], PickerCloseButton) ||
      !matches(picker[2], PickerScroll) ||
      PickerPanel->IsVisible() != (Picker != PickerMode::None) ||
      ContentScroll->Content().GetTheme() != theme ||
      PickerScroll->Content().GetTheme() != theme)
    return out;
  for (std::size_t i = 0; i + 1 < main.size(); ++i)
    if (!main[i]->GetChildren().empty())
      return out;
  for (const auto &child : picker)
    if (!child->GetChildren().empty())
      return out;

  const auto dock =
      PreviewDock->InspectHostedStorage(*theme, preview, *outer[1]);
  out.grid = InspectGridStorage();
  if (!dock.supported || !out.grid.supported)
    return out;

  const bool profile = StlSourceStorage::SupportedProfile();
  StlSourceStorage children, tabs, text, callbacks, total;
  bool actionsKnown = true;
  const auto requiredAction = [&](const CallbackStorageSnapshot &snapshot)
  {
    actionsKnown &= snapshot.present && snapshot.supported;
    callbacks.Add(snapshot.requests);
  };
  for (const auto *scroll : {ContentScroll, PickerScroll})
    requiredAction(InspectKnownOwnerCallback<GridLayoutAction>(
        scroll->GetAfterScrollLayout(), this, profile));
  const auto tabAction = [&](const UGuiTabBar &bar, TabAction::Bar role)
  {
    const auto *action = bar.GetOnTabChanged().target<TabAction>();
    actionsKnown &= action && action->bar == role;
    requiredAction(InspectKnownOwnerCallback<TabAction>(
        bar.GetOnTabChanged(), this, profile));
  };
  tabAction(*MainTabs, TabAction::Bar::Main);
  tabAction(*ObjectPoolTabs, TabAction::Bar::Pool);
  tabAction(*SectionTabs, TabAction::Bar::Section);
  requiredAction(
      InspectKnownOwnerCallback<
          ButtonAction<&UWorldGenPaletteScreen::ActivatePrimaryAction>>(
          PrimaryButton->GetOnClick(), this, profile));
  requiredAction(
      InspectKnownOwnerCallback<
          ButtonAction<&UWorldGenPaletteScreen::OnResetSection>>(
          ResetButton->GetOnClick(), this, profile));
  requiredAction(
      InspectKnownOwnerCallback<
          ButtonAction<&UWorldGenPaletteScreen::ClosePicker>>(
          PickerCloseButton->GetOnClick(), this, profile));
  const auto &change = PreviewDock->OnChange;
  if (change)
  {
    using TerrainAction =
        ButtonAction<&UWorldGenPaletteScreen::OpenTerrainPicker>;
    using OreAction = ButtonAction<&UWorldGenPaletteScreen::ToggleOre>;
    if (change.target<TerrainAction>())
      requiredAction(
          InspectKnownOwnerCallback<TerrainAction>(change, this, profile));
    else
      requiredAction(
          InspectKnownOwnerCallback<OreAction>(change, this, profile));
  }
  if (!actionsKnown)
    return out;

  const auto countChildren = [&](const UGuiWidget &widget)
  {
    children.Buffer(widget.GetChildren().capacity(),
                    sizeof(std::unique_ptr<UGuiWidget>));
  };
  countChildren(*Root);
  countChildren(*Panel);
  for (const auto &child : main)
    countChildren(*child);
  for (const auto &child : picker)
    countChildren(*child);
  for (const auto *bar : {MainTabs, ObjectPoolTabs})
  {
    tabs.Buffer(bar->GetTabLabels().capacity(), sizeof(std::string));
    tabs.Buffer(bar->GetEnabledTabs().capacity() / CHAR_BIT, 1);
    for (const auto &label : bar->GetTabLabels())
      tabs.Text(label);
  }
  tabs.Add(out.grid.sectionTabBytes);
  for (const auto *label : {BannerLabel, TooltipLabel})
    text.Text(label->GetText());
  for (const auto *button : {PrimaryButton, ResetButton, PickerCloseButton})
    text.Text(button->GetLabel());
  for (const auto *value :
       {&SelectedEntryId, &SelectedTerrainSlot, &SelectedOreSlot,
        &PickerTerrainSlot, &RequestedTerrainSlot})
    text.Text(*value);
  text.Add(out.grid.pickerTitleBytes);

  out.bindingsMatch = true;
  out.screenBytes = sizeof(*this);
  out.widgetBytes = 3 * sizeof(UGuiPanel) + 3 * sizeof(UGuiLabel) +
                    3 * sizeof(UGuiButton) + 3 * sizeof(UGuiTabBar) +
                    2 * sizeof(UGuiScrollView);
  out.widgets = 2 + main.size() + picker.size() + dock.widgets +
                ContentScroll->Content().GetChildren().size() +
                PickerScroll->Content().GetChildren().size();
  out.childrenBytes = children.bytes.requested;
  out.tabBytes = tabs.bytes.requested;
  out.textBytes = text.bytes.requested;
  out.callbackBytes = callbacks.bytes.requested;
  out.previewBytes = dock.requested;
  out.previewTexturePresent = dock.texturePresent;
  for (const auto bytes :
       {out.screenBytes, out.widgetBytes, out.childrenBytes, out.tabBytes,
        out.textBytes, out.callbackBytes, out.previewBytes,
        out.grid.contentBytes, out.grid.pickerBytes})
    total.Add(bytes);
  out.totalBytes = total.bytes.requested;
  out.supported = total.bytes.supported && children.bytes.supported &&
                  tabs.bytes.supported && text.bytes.supported &&
                  callbacks.bytes.supported;
  return out;
}

} // namespace cutum
