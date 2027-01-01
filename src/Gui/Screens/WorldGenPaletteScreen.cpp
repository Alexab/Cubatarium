#include "Gui/Screens/WorldGenPaletteScreen.h"

#include "Gui/Interfaces/IUGuiIconSource.h"
#include "Gui/Interfaces/IUWorldGenPaletteViewModel.h"
#include "Gui/Layout/DockedOverlayLayout.h"
#include "Gui/Preview/ContentPreviewDock.h"
#include "Gui/Preview/ContentPreviewRenderer.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiScrollView.h"
#include "Gui/Widgets/GuiTabBar.h"
#include "ResourcePacks/BlockNameUtil.h"
#include "WorldGen/Core/WorldGenSets.h"
#include <algorithm>
#include <iterator>
#include <new>
#include <string_view>

namespace cutum
{

namespace
{

constexpr std::string_view kAddObjectLabel = "+ Add object";
constexpr std::string_view kChangeBlockLabel = "Change block";
constexpr std::string_view kToggleOreLabel = "Toggle enabled";

const char *DefaultBlockForTerrainSlot(const std::string &slotName)
{
  if (slotName == "surface")
  {
    return "grass";
  }
  if (slotName == "subsurface")
  {
    return "dirt";
  }
  if (slotName == "stone")
  {
    return "stone";
  }
  if (slotName == "water")
  {
    return "water";
  }
  if (slotName == "lava")
  {
    return "lava";
  }
  return nullptr;
}

} // namespace

UWorldGenPaletteScreen::UWorldGenPaletteScreen(
    IUWorldGenPaletteViewModel *viewModel, IUContentCatalog *catalog,
    IUGuiIconSource *icons, UContentPreviewRenderer *previewRenderer)
    : ViewModel(viewModel), Catalog(catalog), Icons(icons),
      PreviewRenderer(previewRenderer)
{
}

UWorldGenPaletteScreen::~UWorldGenPaletteScreen() = default;

void UWorldGenPaletteScreen::SetVisible(bool visible)
{
  Visible = visible;
  if (Root)
  {
    Root->SetVisible(visible);
  }
  if (!visible)
  {
    ClosePicker();
    SelectedEntryId.clear();
    SelectedTerrainSlot.clear();
    SelectedOreSlot.clear();
    RequestedTab = ActiveTab;
    RequestedPoolTab = ObjectPoolTab;
    RequestedSectionTab = SectionTab;
    PreviewDirty = true;
    SyncPrimaryAction();
  }
  else
  {
    ContentDirty = true;
    RelayoutPanel();
  }
}

void UWorldGenPaletteScreen::Toggle() { SetVisible(!Visible); }

void UWorldGenPaletteScreen::OnViewportChanged(int width, int height)
{
  UGuiScreenBase::OnViewportChanged(width, height);
  RelayoutPanel();
}

void UWorldGenPaletteScreen::SetPointerPosition(int x, int y)
{
  PointerX = x;
  PointerY = y;
}

void UWorldGenPaletteScreen::SetPointerPressed(bool pressed)
{
  PointerPressed = pressed;
}

void UWorldGenPaletteScreen::Update(double dt)
{
  if (!Built)
  {
    return;
  }
  if (!PointerPressed)
  {
    try
    {
      if (Visible && ContentDirty)
        RebuildMainContent();
      if (PickerDirty)
        PublishPicker();
      if (PreviewDirty)
      {
        SyncPreviewDock();
        PreviewDirty = false;
      }
    }
    catch (const std::bad_alloc &)
    {
      // The published rows remain valid while preparation is retried.
      return;
    }
  }
  if (Visible)
  {
    if (HasPreviewPane())
      PreviewDock->Update(dt);
    UpdateTooltip();
  }
}

bool UWorldGenPaletteScreen::HasPreviewPane() const
{
  return PreviewDock && PreviewDock->GetPanel()->IsVisible();
}

UWorldGenPaletteScreen::PrimaryAction
UWorldGenPaletteScreen::CurrentPrimaryAction() const
{
  if (ActiveTab == 0)
    return PrimaryAction::AddObject;
  if (!HasPreviewPane())
  {
    if (ActiveTab == 1 && !SelectedTerrainSlot.empty())
      return PrimaryAction::ChangeBlock;
    if (ActiveTab == 2 && !SelectedOreSlot.empty())
      return PrimaryAction::ToggleOre;
  }
  return PrimaryAction::None;
}

void UWorldGenPaletteScreen::SyncPrimaryAction()
{
  if (!PrimaryButton)
    return;
  const auto action = CurrentPrimaryAction();
  PrimaryButton->SetVisible(action != PrimaryAction::None);
  switch (action)
  {
  case PrimaryAction::AddObject:
    PrimaryButton->AssignLabel(kAddObjectLabel);
    break;
  case PrimaryAction::ChangeBlock:
    PrimaryButton->AssignLabel(kChangeBlockLabel);
    break;
  case PrimaryAction::ToggleOre:
    PrimaryButton->AssignLabel(kToggleOreLabel);
    break;
  case PrimaryAction::None:
    break;
  }
}

void UWorldGenPaletteScreen::ActivatePrimaryAction()
{
  if (!Visible)
    return;
  switch (CurrentPrimaryAction())
  {
  case PrimaryAction::AddObject:
    OpenObjectPicker();
    break;
  case PrimaryAction::ChangeBlock:
    OpenTerrainPicker();
    break;
  case PrimaryAction::ToggleOre:
    ToggleOre();
    break;
  case PrimaryAction::None:
    break;
  }
}

void UWorldGenPaletteScreen::RelayoutPanel()
{
  if (!Panel || !Theme)
  {
    return;
  }
  const DockedLayout layout = DockedOverlayLayout::Compute(
      ViewportW, ViewportH, GetContentOffsetX(), GetContentOffsetY(), 65, 28,
      *Theme);
  if (RootShell)
  {
    RootShell->SetBounds(
        {GetContentOffsetX(), GetContentOffsetY(), ViewportW, ViewportH});
  }
  Panel->SetBounds(layout.main);
  if (PreviewDock)
  {
    const bool showPreview = layout.preview.W > 0;
    if (HasPreviewPane() != showPreview)
    {
      // A release from the old pane must not activate a relocated action.
      PrimaryButton->ClearPressState();
      PreviewDock->ChangeButton->ClearPressState();
      PreviewDock->PanelShell->SetVisible(showPreview);
      PreviewDirty = true;
    }
    PreviewDock->Relayout(layout.preview);
  }

  const int panelX = layout.main.X;
  const int panelY = layout.main.Y;
  const int panelW = layout.main.W;
  const int panelH = layout.main.H;

  const int pad = Theme->Padding;
  const int tabH = Theme->TabBarHeight;
  int y = panelY + pad;
  if (BannerLabel)
  {
    const int bannerH = BannerLabel->GetPreferredHeight();
    BannerLabel->SetBounds({panelX + pad, y, panelW - pad * 2, bannerH});
    y += bannerH + std::max(4, pad / 2);
  }
  if (MainTabs)
  {
    MainTabs->SetBounds({panelX + pad, y, panelW - pad * 2, tabH});
    y += tabH + pad;
  }
  const bool objectsTab = ActiveTab == 0;
  if (ObjectPoolTabs)
  {
    ObjectPoolTabs->SetVisible(objectsTab);
    if (objectsTab)
    {
      ObjectPoolTabs->SetBounds({panelX + pad, y, panelW - pad * 2, tabH});
      y += tabH + pad;
    }
  }
  if (SectionTabs)
  {
    const bool showSections =
        objectsTab && !SectionTabs->GetTabLabels().empty();
    SectionTabs->SetVisible(showSections);
    if (showSections)
    {
      SectionTabs->SetBounds({panelX + pad, y, panelW - pad * 2, tabH});
      y += tabH + pad;
    }
  }
  if (PrimaryButton)
  {
    SyncPrimaryAction();
  }
  const bool showPrimary = PrimaryButton && PrimaryButton->IsVisible();
  const int buttonH = tabH;
  const int btnGap = std::max(4, pad / 2);
  const int bottomH =
      (showPrimary ? (buttonH + btnGap) : 0) + buttonH + pad;
  if (ContentScroll)
  {
    const int contentH =
        std::max(24, panelH - (y - panelY) - bottomH - pad);
    ContentScroll->SetBounds({panelX + pad, y, panelW - pad * 2, contentH});
    y += contentH + pad;
    ContentScroll->LayoutContent();
  }
  if (PrimaryButton)
  {
    PrimaryButton->SetBounds({panelX + pad, y, panelW - pad * 2, buttonH});
    if (showPrimary)
      y += buttonH + btnGap;
  }
  if (ResetButton)
  {
    ResetButton->SetBounds({panelX + pad, y, panelW - pad * 2, buttonH});
  }

  if (PickerPanel && PickerPanel->IsVisible())
  {
    const int pickW = panelW * 85 / 100;
    const int pickH = panelH * 85 / 100;
    const int pickX = panelX + (panelW - pickW) / 2;
    const int pickY = panelY + (panelH - pickH) / 2;
    PickerPanel->SetBounds({pickX, pickY, pickW, pickH});
    int py = pickY + pad;
    if (PickerTitleLabel)
    {
      const int pickerTitleH = PickerTitleLabel->GetPreferredHeight();
      PickerTitleLabel->SetBounds(
          {pickX + pad, py, pickW - pad * 2, pickerTitleH});
      py += pickerTitleH + std::max(4, pad / 2);
    }
    if (PickerCloseButton)
    {
      PickerCloseButton->SetBounds({pickX + pad, py, pickW - pad * 2, tabH});
      py += tabH + pad;
    }
    if (PickerScroll)
    {
      PickerScroll->SetBounds(
          {pickX + pad, py, pickW - pad * 2,
           std::max(0, pickH - (py - pickY) - pad)});
      PickerScroll->LayoutContent();
    }
  }
}

std::vector<CatalogEntry>
UWorldGenPaletteScreen::CollectCatalogEntries(ContentKind kind) const
{
  std::vector<CatalogEntry> out;
  if (!Catalog)
  {
    return out;
  }
  for (const std::string &typeId : Catalog->GetTypeIds(kind))
  {
    auto entries = Catalog->GetEntries(kind, typeId);
    out.insert(out.end(), std::make_move_iterator(entries.begin()),
               std::make_move_iterator(entries.end()));
  }
  std::sort(out.begin(), out.end(),
            [](const CatalogEntry &a, const CatalogEntry &b)
            { return a.displayName < b.displayName; });
  return out;
}

std::string UWorldGenPaletteScreen::DisplayNameForId(
    ContentKind kind, const std::string &id,
    const std::vector<CatalogEntry> &entries) const
{
  for (const CatalogEntry &entry : entries)
  {
    if (entry.Id == id)
    {
      return entry.displayName;
    }
  }
  if (kind == ContentKind::Block)
  {
    return HumanizeBlockName(id);
  }
  return id;
}

GLuint UWorldGenPaletteScreen::IconForEntry(ContentKind kind,
                                            const std::string &id) const
{
  if (!Icons || id.empty())
  {
    return 0;
  }
  if (kind == ContentKind::Block)
  {
    return Icons->GetBlockIconTexture(id);
  }
  return Icons->GetObjectIconTexture(id);
}

void UWorldGenPaletteScreen::SelectEntry(ContentKind kind,
                                         const std::string &id,
                                         const std::string &terrainSlot,
                                         const std::string &oreSlot)
{
  auto nextId = id;
  auto nextTerrain = terrainSlot;
  auto nextOre = oreSlot;
  SelectedKind = kind;
  SelectedEntryId.swap(nextId);
  SelectedTerrainSlot.swap(nextTerrain);
  SelectedOreSlot.swap(nextOre);
  PreviewDirty = true;
  ApplySlotSelection();
  SyncPrimaryAction();
}

std::string
UWorldGenPaletteScreen::StoredTerrainBlock(const std::string &slotName) const
{
  if (!ViewModel || !ViewModel->HasWorld())
  {
    return {};
  }
  const auto &sets = ViewModel->GetWorldGenSets();
  const auto it = sets.Terrain.find(slotName);
  if (it == sets.Terrain.end())
  {
    return {};
  }
  return it->second.Block;
}

std::string
UWorldGenPaletteScreen::EffectiveTerrainBlock(const std::string &slotName) const
{
  const std::string stored = StoredTerrainBlock(slotName);
  if (!stored.empty())
  {
    return stored;
  }
  const char *fallback = DefaultBlockForTerrainSlot(slotName);
  return fallback ? std::string(fallback) : std::string();
}

void UWorldGenPaletteScreen::RenderPreview()
{
  if (Visible && HasPreviewPane())
  {
    PreviewDock->RenderIfDirty();
  }
}

std::unordered_map<std::string, WorldGenObjectSection> *
UWorldGenPaletteScreen::ObjectPool(int tab) const
{
  if (!ViewModel || !ViewModel->HasWorld())
    return nullptr;
  auto &sets = ViewModel->GetWorldGenSetsMutable();
  switch (tab)
  {
  case 0:
    return &sets.VegetationSections;
  case 1:
    return &sets.GroundCoverSections;
  case 2:
    return &sets.DecorationSections;
  case 3:
    return &sets.StructureSections;
  default:
    return nullptr;
  }
}

void UWorldGenPaletteScreen::OpenObjectPicker()
{
  if (ActiveTab != 0)
    return;
  RequestedPicker = PickerMode::Object;
  RequestedTerrainSlot.clear();
  PickerDirty = true;
}

void UWorldGenPaletteScreen::OpenTerrainPicker()
{
  if (ActiveTab != 1 || SelectedTerrainSlot.empty())
    return;
  RequestedTerrainSlot = SelectedTerrainSlot;
  RequestedPicker = PickerMode::TerrainSlot;
  PickerDirty = true;
}

void UWorldGenPaletteScreen::ToggleOre()
{
  if (ActiveTab != 2 || !ViewModel || !ViewModel->HasWorld() ||
      SelectedOreSlot.empty())
    return;
  auto &ore = ViewModel->GetWorldGenSetsMutable().Ores[SelectedOreSlot];
  ore.Enabled = !ore.Enabled;
  SaveSets();
  ContentDirty = true;
}

void UWorldGenPaletteScreen::ClosePicker()
{
  Picker = RequestedPicker = PickerMode::None;
  PickerTerrainSlot.clear();
  RequestedTerrainSlot.clear();
  PickerDirty = true;
  if (PickerPanel)
  {
    PickerPanel->SetVisible(false);
    PickerPanel->SetBounds({0, 0, 0, 0});
  }
}

void UWorldGenPaletteScreen::OnPickerPick(const std::string &id)
{
  if (!ViewModel || !ViewModel->HasWorld() || id.empty())
  {
    ClosePicker();
    return;
  }

  if (Picker == PickerMode::Object)
  {
    auto *pool = ObjectPool(ObjectPoolTab);
    const auto &keys = SectionTabs->GetTabLabels();
    if (!pool || SectionTab >= static_cast<int>(keys.size()))
      return;
    const auto section = pool->find(keys[SectionTab]);
    if (section == pool->end())
    {
      // The model can change independently; refresh the section view.
      ClosePicker();
      ContentDirty = true;
      return;
    }
    WorldGenObjectEntry entry;
    entry.ObjectName = id;
    entry.Weight = 1;
    entry.Spacing = 32;
    section->second.Entries.push_back(std::move(entry));
  }
  else
  {
    auto nextBlock = id;
    auto nextSelected = id;
    auto nextTerrain = PickerTerrainSlot;
    auto &slot = ViewModel->GetWorldGenSetsMutable()
                     .Terrain.try_emplace(PickerTerrainSlot)
                     .first->second;
    slot.Block.swap(nextBlock);
    SelectedTerrainSlot.swap(nextTerrain);
    SelectedEntryId.swap(nextSelected);
    SelectedKind = ContentKind::Block;
    PreviewDirty = true;
  }

  ClosePicker();
  ContentDirty = true;
  SaveSets();
}

void UWorldGenPaletteScreen::SaveSets()
{
  if (!ViewModel || !ViewModel->HasWorld())
  {
    return;
  }
  ViewModel->SetWorldGenSets(ViewModel->GetWorldGenSets());
  ViewModel->SaveWorldGenSetsToDisk();
}

void UWorldGenPaletteScreen::OnResetSection()
{
  if (!ViewModel || !ViewModel->HasWorld())
  {
    return;
  }
  WorldGenSets defaults = BuildDefaultWorldGenSets();
  WorldGenSets sets = ViewModel->GetWorldGenSets();
  if (ActiveTab == 0)
  {
    switch (ObjectPoolTab)
    {
    case 0:
      sets.VegetationSections = defaults.VegetationSections;
      break;
    case 1:
      sets.GroundCoverSections = defaults.GroundCoverSections;
      break;
    case 2:
      sets.DecorationSections = defaults.DecorationSections;
      break;
    case 3:
      sets.StructureSections = defaults.StructureSections;
      break;
    default:
      break;
    }
  }
  else if (ActiveTab == 1)
  {
    sets.Terrain.clear();
  }
  else
  {
    sets.Ores.clear();
  }
  ViewModel->SetWorldGenSets(std::move(sets));
  SaveSets();
  ContentDirty = true;
}

} // namespace cutum
