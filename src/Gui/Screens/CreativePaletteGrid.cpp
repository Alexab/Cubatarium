#include "Gui/Screens/CreativePaletteScreen.h"
#include "Content/IUContentCatalog.h"
#include "Core/Memory/CallbackStorageSource.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Core/Utf8Util.h"
#include "Game/Inventory/SlotInteraction.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Interfaces/IUGuiIconSource.h"
#include "Gui/Interfaces/IUPaletteSession.h"
#include "Gui/Layout/GuiLayout.h"
#include "Gui/Layout/GuiTooltipLayout.h"
#include "Gui/Layout/PlayerWindowLayout.h"
#include "Gui/Preview/ContentPreviewDock.h"
#include "Gui/Preview/ContentPreviewRenderer.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiScrollView.h"
#include "Gui/Widgets/GuiSlot.h"
#include "Gui/Widgets/GuiTabBar.h"
#include "Gui/Widgets/GuiTextInput.h"
#include "Items/ItemDefinition.h"
#include "ResourcePacks/BlockNameUtil.h"
#include <algorithm>
#include <new>
#include <typeinfo>
#include <unordered_set>

namespace cutum
{

namespace
{
constexpr size_t kGridChunkSize = 256;
constexpr size_t kBackgroundIconChecks = 64;
} // namespace

class UCreativePaletteScreen::GridSlot final : public UGuiSlot
{
public:
  using UGuiSlot::UGuiSlot;
  std::string SpawnHint;
};

struct UCreativePaletteScreen::GridClickAction
{
  UCreativePaletteScreen *owner;
  size_t index;
  void operator()() const { owner->ClickGridSlot(index); }
};

struct UCreativePaletteScreen::GridDragAction
{
  UCreativePaletteScreen *owner;
  size_t index;
  void operator()() const { owner->DragGridSlot(index); }
};

const UCreativePaletteScreen::GridWidgets &
UCreativePaletteScreen::GridChildren() const
{
  static const GridWidgets empty;
  return Scroll ? Scroll->Content().GetChildren() : empty;
}

UCreativePaletteScreen::GridSlot &
UCreativePaletteScreen::GridSlotAt(size_t index) const
{
  return static_cast<GridSlot &>(*GridChildren()[index]);
}

size_t UCreativePaletteScreen::GetGridEntryCount() const
{
  return GridChildren().size();
}

bool UCreativePaletteScreen::PickGridSlot(int x, int y, SlotAddress &out) const
{
  if (!Visible || !Scroll || !Scroll->GetBounds().Contains(x, y))
  {
    return false;
  }
  const auto [first, end] = VisibleGridRange();
  for (size_t i = first; i < end; ++i)
  {
    const auto &slot = GridSlotAt(i);
    if (!slot.IsVisible() || !slot.GetBounds().Contains(x, y))
    {
      continue;
    }
    out = SlotAddress{};
    out.surface = SlotSurface::PaletteGrid;
    out.paletteKind = GridKind;
    out.entryId = GridViews[i].ref.Id;
    out.bar = 0;
    out.slot = 0;
    return true;
  }
  return false;
}

void UCreativePaletteScreen::UpdateTooltip()
{
  if (!TooltipLabel || !Theme)
  {
    return;
  }
  std::string text;
  int tipX = PointerX;
  int tipY = PointerY;
  if (SubTabs && SubTabs->GetBounds().Contains(PointerX, PointerY) &&
      !SubTabs->GetTabLabels().empty())
  {
    const auto bounds = SubTabs->GetBounds();
    const auto &labels = SubTabs->GetTabLabels();
    const int count = static_cast<int>(labels.size());
    const int index = std::min(
        count - 1, (PointerX - bounds.X) / std::max(1, bounds.W / count));
    text = labels[static_cast<size_t>(index)];
  }
  else
  {
    size_t index = GetGridEntryCount();
    if (HoldTimer >= kHoldTooltipSeconds && HoldSlotIndex >= 0)
      index = static_cast<size_t>(HoldSlotIndex);
    else if (Scroll && Scroll->GetBounds().Contains(PointerX, PointerY))
    {
      const auto [first, end] = VisibleGridRange();
      for (size_t i = first; i < end; ++i)
        if (GridSlotAt(i).GetBounds().Contains(PointerX, PointerY))
        {
          index = i;
          break;
        }
    }
    if (index < GetGridEntryCount())
    {
      const auto &id = GridViews[index].ref.Id;
      const auto &slot = GridSlotAt(index);
      text = slot.GetLabel().empty() ? HumanizeBlockName(id) : slot.GetLabel();
      if (!slot.SpawnHint.empty())
        text += "\n" + std::string(Tr(slot.SpawnHint.c_str()));
      if (GridKind == ContentKind::Item && Session)
      {
        text = BuildItemTooltipText(
            text, Session->GetPaletteItemDefinition(id), 0.f, false,
            Context ? Context->GetLanguage() : UiLanguage::English);
      }
      if (tipX < 0 || tipY < 0)
      {
        const auto bounds = slot.GetBounds();
        tipX = bounds.X + bounds.W / 2;
        tipY = bounds.Y + bounds.H / 2;
      }
    }
  }

  if (text.empty() || tipX < 0 || tipY < 0)
  {
    TooltipLabel->SetVisible(false);
    return;
  }

  GuiRect viewport{GetContentOffsetX(), GetContentOffsetY(), ViewportW,
                   ViewportH};
  if (Hosted)
  {
    viewport =
        PlayerWindowLayout::Compute(ViewportW, ViewportH, Metrics,
                                    GetContentOffsetX(), GetContentOffsetY())
            .Window;
    viewport.Y += Theme->TitleBarHeight;
    viewport.H -= Theme->TitleBarHeight;
  }
  const int textW = MeasureTooltipTextWidth(text, *Theme, Renderer);
  LayoutTooltipNearPointer(*TooltipLabel, text, tipX, tipY, viewport, *Theme,
                           textW);
}

void UCreativePaletteScreen::Update(double dt) try
{
  if (!Visible || !Panel || !Catalog || !Theme)
  {
    return;
  }
  RelayoutPanel();
  SyncHotbarStrip();

  SyncTypeTabs();
  if (!Built && !PointerPressed)
    RebuildGrid();
  else if (Built && !IsGridComplete())
    AppendGridSlotsChunk();

  if (IsGridComplete() && GridPreviewPending)
  {
    SyncPreviewDock();
    GridPreviewPending = false;
  }
  if (Icons && Built)
  {
    RegisterGridIcons();
    const size_t visibleWork = WarmVisibleGridIcons();
    if (GridKind == ContentKind::Block)
      Icons->WarmupBlockIcons(4 - visibleWork);
    if (GridKind == ContentKind::Item)
      Icons->WarmupItemIcons(8);
    RefreshGridIconTextures();
  }

  if (PointerPressed)
  {
    int slotUnderPointer = -1;
    if (Scroll && Scroll->GetBounds().Contains(PointerX, PointerY))
    {
      const auto [first, end] = VisibleGridRange();
      for (size_t i = first; i < end; ++i)
        if (GridSlotAt(i).GetBounds().Contains(PointerX, PointerY))
        {
          slotUnderPointer = static_cast<int>(i);
          break;
        }
    }
    if (slotUnderPointer < 0 || slotUnderPointer != HoldSlotIndex)
      HoldTimer = 0.0;
    else
      HoldTimer += dt;
    HoldSlotIndex = slotUnderPointer;
  }

  if (PreviewDock)
  {
    PreviewDock->Update(dt);
  }
  UpdateTooltip();
}
catch (const std::bad_alloc &)
{
  // Each publication retains enough state to retry on the next update.
}

void UCreativePaletteScreen::SyncPreviewDock()
{
  if (!PreviewDock)
  {
    return;
  }
  if (SelectedEntryId.empty() || !PreviewRenderer ||
      !PreviewRenderer->SupportsKind(GridKind))
  {
    PreviewDock->ClearSelection();
    return;
  }
  const std::string *label = &SelectedEntryId;
  for (size_t i = 0; i < GetGridEntryCount(); ++i)
    if (GridViews[i].ref.Id == SelectedEntryId)
    {
      label = &GridSlotAt(i).GetLabel();
      break;
    }
  PreviewDock->SetSelection(GridKind, SelectedEntryId, *label);
}

void UCreativePaletteScreen::RebuildGrid()
{
  if (!Scroll || !Catalog || !Session || !Theme)
    return;

  std::vector<InventoryEntryView> views;
  if (SearchInput && !SearchInput->GetText().empty())
  {
    auto normalizeSearch = [](std::string s)
    {
      std::replace(s.begin(), s.end(), '_', ' ');
      return s;
    };
    const std::string queryNorm =
        normalizeSearch(Utf8::ToLower(SearchInput->GetText()));
    auto types = Catalog->GetTypeIds(Kind);
    if (types.empty())
      types.push_back("misc");
    std::unordered_set<std::string> seen;
    const InventoryMode mode = CurrentListingMode();
    for (const std::string &typeId : types)
    {
      auto groupViews = Session->GetEntries(Kind, typeId, mode);
      for (auto &v : groupViews)
      {
        if (!seen.insert(v.ref.Id).second)
          continue;
        if (normalizeSearch(Utf8::ToLower(v.ref.Id)).find(queryNorm) !=
                std::string::npos ||
            normalizeSearch(Utf8::ToLower(v.label)).find(queryNorm) !=
                std::string::npos)
        {
          views.push_back(std::move(v));
        }
      }
    }
  }
  else
  {
    const std::string groupId = ActiveTypeId.empty() ? "misc" : ActiveTypeId;
    views = Session->GetEntries(Kind, groupId, CurrentListingMode());
  }
  auto widgets = BuildGridChunk(views, 0, Kind);
  GridViews.swap(views);
  Scroll->Content().GetChildrenMutable().swap(widgets);
  GridKind = Kind;
  Built = true;
  GridPreviewPending = true;
  GridRegisteredIcons = GridIconCursor = GridCacheCursor = 0;
  HoldSlotIndex = -1;
  HoldTimer = 0.0;
  ReleaseMaterializedLabels(0);
  Scroll->LayoutContent();
}

void UCreativePaletteScreen::AppendGridSlotsChunk()
{
  auto &content = Scroll->Content();
  const auto start = GetGridEntryCount();
  auto widgets = BuildGridChunk(GridViews, start, GridKind);
  const auto target = start + widgets.size();
  const auto capacity = GridChildren().capacity();
  if (target > capacity)
    content.ReserveChildren(
        std::max(target, std::min(GridViews.size(), capacity + capacity / 2)));
  for (auto &widget : widgets)
    content.AddChild(std::move(widget));
  ReleaseMaterializedLabels(start);
  Scroll->LayoutContent();
}

UCreativePaletteScreen::GridWidgets UCreativePaletteScreen::BuildGridChunk(
    const std::vector<InventoryEntryView> &views, size_t start,
    ContentKind kind)
{
  const auto count = std::min(kGridChunkSize, views.size() - start);
  GridWidgets widgets;
  widgets.reserve(count);
  for (size_t i = start; i < start + count; ++i)
  {
    const auto &view = views[i];
    const auto &entry = view.ref;
    auto slot = std::make_unique<GridSlot>(Theme);
    slot->SetLabel(view.label);
    slot->SetSelected(entry.Id == SelectedEntryId);
    if (!entry.IsCatalogReference() && entry.count > 0)
      slot->SetCornerHint(std::to_string(entry.count));
    slot->SetWearProgress(entry.wear);
    slot->SetBroken(entry.broken);
    slot->SetOnClick(GridClickAction{this, i});
    slot->SetOnBeginDrag(GridDragAction{this, i});
    if (kind == ContentKind::UCreature &&
        !Session->CanSpawnCreatureByView(entry.Id))
    {
      slot->SetDimmed(true);
      slot->SpawnHint = Session->GetCreatureSpawnBlockedHint(entry.Id);
    }
    widgets.emplace_back(std::move(slot));
  }
  return widgets;
}

void UCreativePaletteScreen::ReleaseMaterializedLabels(size_t start) noexcept
{
  for (size_t i = start; i < GetGridEntryCount(); ++i)
    std::string{}.swap(GridViews[i].label);
}

void UCreativePaletteScreen::ClickGridSlot(size_t index)
{
  const auto &entry = GridViews[index].ref;
  try
  {
    SelectedEntryId = entry.Id;
  }
  catch (const std::bad_alloc &)
  {
    return;
  }
  GridPreviewPending = true;
  try
  {
    SyncPreviewDock();
    GridPreviewPending = false;
  }
  catch (const std::bad_alloc &)
  {
    /* Retry the preview without repeating the slot action. */
  }
  const size_t bar = Hosted ? Session->GetActiveHotbarRow() : 0;
  const size_t selected = Session->GetSelectedSlot(bar);
  if (Session->AssignToHotbar(entry, bar, selected))
  {
    Session->ClearPendingAssignment();
    Session->SelectSlot(bar, selected);
  }
  else
  {
    Session->BeginPendingAssignment(entry);
  }
  for (size_t i = 0; i < GetGridEntryCount(); ++i)
    GridSlotAt(i).SetSelected(GridViews[i].ref.Id == SelectedEntryId);
  if (CurrentListingMode() == InventoryMode::Owned)
    Built = false;
}

void UCreativePaletteScreen::DragGridSlot(size_t index)
{
  const auto &entry = GridViews[index].ref;
  SlotAddress address;
  address.surface = SlotSurface::PaletteGrid;
  address.paletteKind = GridKind;
  address.entryId = entry.Id;
  Session->BeginDragFromSlot(address, entry);
}

void UCreativePaletteScreen::RegisterGridIcons()
{
  const auto end =
      std::min(GetGridEntryCount(), GridRegisteredIcons + kGridChunkSize);
  for (; GridRegisteredIcons < end; ++GridRegisteredIcons)
  {
    auto &slot = GridSlotAt(GridRegisteredIcons);
    const auto &id = GridViews[GridRegisteredIcons].ref.Id;
    GLuint texture = 0;
    if (GridKind == ContentKind::Block)
    {
      texture = Icons->GetBlockIconTextureIfCached(id);
      if (!texture)
        Icons->QueueBlockIcon(id);
    }
    else if (GridKind == ContentKind::Item)
      texture = Icons->GetItemIconTexture(id);
    else if (GridKind == ContentKind::Object)
      texture = Icons->GetObjectIconTextureIfCached(id);
    if (texture)
      slot.SetIconTexture(texture);
  }
}

std::pair<size_t, size_t> UCreativePaletteScreen::VisibleGridRange() const
{
  if (!Scroll || !Theme || GetGridEntryCount() == 0)
    return {};
  const auto viewport = Scroll->GetBounds();
  if (viewport.H <= 0)
    return {};
  const auto content = Scroll->Content().GetBounds();
  const int stride = std::max(1, Theme->HotbarSlotSize + Theme->HotbarSlotGap);
  const size_t columns =
      SlotGridColumnCount(content.W, Theme->HotbarSlotSize,
                          Theme->HotbarSlotGap, 0);
  const int top = std::max(0, viewport.Y - content.Y);
  const auto first =
      std::min(GetGridEntryCount(), size_t(top / stride) * columns);
  const auto end = std::min(
      GetGridEntryCount(),
      size_t((top + viewport.H - 1) / stride + 1) * columns);
  return {first, end};
}

void UCreativePaletteScreen::RefreshGridIconTextures()
{
  const auto count = GetGridEntryCount();
  if (!count ||
      (GridKind != ContentKind::Block && GridKind != ContentKind::Item &&
       GridKind != ContentKind::Object))
    return;
  const auto refresh = [this](size_t i)
  {
    auto &slot = GridSlotAt(i);
    if (slot.GetIconTexture())
      return;
    const auto &id = GridViews[i].ref.Id;
    const auto texture = GridKind == ContentKind::Block
                             ? Icons->GetBlockIconTextureIfCached(id)
                         : GridKind == ContentKind::Item
                             ? Icons->GetItemIconTexture(id)
                             : Icons->GetObjectIconTextureIfCached(id);
    if (texture)
      slot.SetIconTexture(texture);
  };
  const auto [first, end] = VisibleGridRange();
  for (size_t i = first; i < end; ++i)
    refresh(i);
  for (size_t n = 0; n < std::min(count, kBackgroundIconChecks); ++n)
  {
    const auto i = GridCacheCursor % count;
    if (i < first || i >= end)
      refresh(i);
    GridCacheCursor = (i + 1) % count;
  }
}

size_t UCreativePaletteScreen::GetGridIconCount() const
{
  return std::count_if(
      GridChildren().begin(), GridChildren().end(),
      [](const auto &widget)
      { return static_cast<const GridSlot &>(*widget).GetIconTexture() != 0; });
}

PaletteGridStorage UCreativePaletteScreen::InspectGridStorage(
    const IUContentCatalog &catalog,
    const IUPaletteSession &session) const noexcept
{
  PaletteGridStorage out;
  if (&catalog != Catalog || &session != Session || !Context ||
      Theme != &Context->GetTheme() || !Root || !Panel || !Scroll ||
      std::none_of(Root->GetChildren().begin(), Root->GetChildren().end(),
                   [this](const auto &widget) { return widget.get() == Panel; }) ||
      std::none_of(Panel->GetChildren().begin(), Panel->GetChildren().end(),
                   [this](const auto &widget) { return widget.get() == Scroll; }))
    return out;

  out.rows = GridViews.size();
  out.widgets = GetGridEntryCount();
  out.kind = GridKind;
  out.current = Built;
  out.complete = IsGridComplete();
  if (out.widgets > out.rows || GridRegisteredIcons > out.widgets)
    return out;
  StlSourceStorage rows, rowText, children, widgets, widgetText, callbacks,
      total;
  rows.Buffer(GridViews.capacity(), sizeof(InventoryEntryView));
  children.Buffer(GridChildren().capacity(),
                  sizeof(std::unique_ptr<UGuiWidget>));
  for (const auto &row : GridViews)
  {
    rowText.Text(row.ref.Id);
    rowText.Text(row.ref.contentsId);
    rowText.Text(row.label);
  }
  const bool profile = StlSourceStorage::SupportedProfile();
  bool known = profile;
  for (size_t i = 0; i < out.widgets; ++i)
  {
    const auto &widget = GridChildren()[i];
    if (!widget || typeid(*widget) != typeid(GridSlot) ||
        !widget->GetChildren().empty())
      return out;
    const auto &slot = GridSlotAt(i);
    if (slot.GetTheme() != Theme || !GridViews[i].label.empty())
      return out;
    widgets.Add(sizeof(GridSlot));
    children.Buffer(slot.GetChildren().capacity(),
                    sizeof(std::unique_ptr<UGuiWidget>));
    widgetText.Text(slot.GetLabel());
    widgetText.Text(slot.GetCornerHint());
    widgetText.Text(slot.GetCountHint());
    widgetText.Text(slot.SpawnHint);
    const auto click = InspectKnownOwnerCallback<GridClickAction>(
        slot.GetOnClick(), this, profile);
    const auto drag = InspectKnownOwnerCallback<GridDragAction>(
        slot.GetOnBeginDrag(), this, profile);
    known &= click.supported && click.present &&
             slot.GetOnClick().target<GridClickAction>()->index == i &&
             drag.supported && drag.present &&
             slot.GetOnBeginDrag().target<GridDragAction>()->index == i &&
             !slot.GetOnActivate();
    out.callbacks += size_t(click.present) + size_t(drag.present) +
                     size_t(bool(slot.GetOnActivate()));
    callbacks.Add(click.requests);
    callbacks.Add(drag.requests);
  }
  out.row_bytes = rows.bytes.requested;
  out.row_text_bytes = rowText.bytes.requested;
  out.child_bytes = children.bytes.requested;
  out.widget_bytes = widgets.bytes.requested;
  out.widget_text_bytes = widgetText.bytes.requested;
  out.callback_bytes = callbacks.bytes.requested;
  out.supported = known;
  for (const auto &part :
       {rows.bytes, rowText.bytes, children.bytes, widgets.bytes,
        widgetText.bytes, callbacks.bytes})
  {
    total.Add(part.requested);
    out.supported &= part.supported;
  }
  out.requested = total.bytes.requested;
  out.supported &= total.bytes.supported;
  return out;
}

size_t UCreativePaletteScreen::WarmVisibleGridIcons()
{
  if (GridKind == ContentKind::Item)
    return 0;
  const auto [first, end] = VisibleGridRange();
  const auto count = end - first;
  size_t work = 0;
  for (size_t scanned = 0; scanned < count && work < 4; ++scanned)
  {
    const size_t i = first + GridIconCursor++ % count;
    auto &slot = GridSlotAt(i);
    if (slot.GetIconTexture() ||
        !slot.GetBounds().Intersects(Scroll->GetBounds()))
      continue;
    ++work;
    const auto &id = GridViews[i].ref.Id;
    const auto texture = GridKind == ContentKind::Block
                             ? Icons->GetBlockIconTexture(id)
                         : GridKind == ContentKind::Object
                             ? Icons->GetObjectIconTexture(id)
                         : GridKind == ContentKind::UCreature
                             ? Icons->GetCreatureIconTexture(id)
                             : Icons->GetSkinIconTexture(id);
    slot.SetIconTexture(texture);
  }
  return work;
}

void UCreativePaletteScreen::LayoutGridInScroll()
{
  if (!Scroll || !Theme)
  {
    return;
  }
  const GuiRect contentRect = Scroll->Content().GetBounds();
  const int slotSize = Theme->HotbarSlotSize;
  const int gap = Theme->HotbarSlotGap;
  const int viewportW = contentRect.W;
  const int viewportH = std::max(1, Scroll->GetBounds().H);
  const int cols = SlotGridColumnCount(viewportW, slotSize, gap, 0);
  const int contentTop = contentRect.Y;

  int x = contentRect.X;
  int y = contentTop;
  for (size_t i = 0; i < GetGridEntryCount(); ++i)
  {
    auto &slot = GridSlotAt(i);
    slot.SetBounds({x, y, slotSize, slotSize});
    slot.SetDrawClip(Scroll->GetBounds());
    if ((i + 1) % static_cast<size_t>(cols) == 0)
    {
      x = contentRect.X;
      y += slotSize + gap;
    }
    else
    {
      x += slotSize + gap;
    }
  }

  const int rows = static_cast<int>((GetGridEntryCount() + cols - 1) / cols);
  const int contentHeight =
      std::max(viewportH, rows * (slotSize + gap) - (rows > 0 ? gap : 0) + 8);
  Scroll->Content().SetBounds(
      {contentRect.X, contentTop, viewportW, contentHeight});
}

} // namespace cutum
