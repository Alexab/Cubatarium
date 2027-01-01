#include "Gui/Screens/InGameHudScreen.h"
#include "Core/Memory/CallbackStorageSource.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Game/Inventory/SlotInteraction.h"
#include "Game/WorldGameMode.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Interfaces/IUGuiIconSource.h"
#include "Gui/Interfaces/IUHudViewModel.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiSlot.h"
#include "Gui/Widgets/GuiWidget.h"
#include "Gui/Widgets/HudVitalsWidget.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <type_traits>
#include <typeinfo>

#if defined(__ANDROID__)
#include "Gui/Widgets/GuiTouchControls.h"
#endif

namespace cutum
{

namespace
{
// Grow the only potentially throwing destination before any widget becomes
// reachable through the HUD. Moving a unique_ptr into reserved space is noexcept.
template <class Widget, size_t N>
void AttachHudGroup(UGuiPanel &root, std::array<std::unique_ptr<Widget>, N> &widgets)
{
  root.ReserveChildren(root.GetChildren().size() + N);
  for (auto &widget : widgets)
    root.AddChild(std::move(widget));
}
} // namespace

struct UInGameHudScreen::SelectSlotAction
{
  UInGameHudScreen *owner;
  size_t bar, index;
  void operator()() const
  {
    if (!owner->Session->ApplyPendingAssignment(bar, index))
      owner->Session->SelectSlot(bar, index);
  }
};

struct UInGameHudScreen::DragSlotAction
{
  UInGameHudScreen *owner;
  size_t bar, index;
  void operator()() const
  {
    auto &session = *owner->Session;
    const auto entry = session.GetHotbarEntryRef(bar, index);
    if (!entry.empty)
    {
      SlotAddress address;
      address.surface = SlotSurface::Hotbar;
      address.bar = bar;
      address.slot = index;
      session.BeginDragFromSlot(address, entry);
    }
  }
};

UInGameHudScreen::UInGameHudScreen(IUHudViewModel *session, const GuiTheme *theme,
                                   IUGuiIconSource *icons)
    : Session(session), Theme(theme), Icons(icons)
{
}

UInGameHudScreen::~UInGameHudScreen() = default;

void UInGameHudScreen::SetHudSettings(HudVitalsLayout layout,
                                      HudVitalsStyle style,
                                      bool showWorldMeta) noexcept
{
  if (VitalsLayout != layout || VitalsStyle != style ||
      ShowWorldMeta != showWorldMeta)
  {
    VitalsLayout = layout;
    VitalsStyle = style;
    ShowWorldMeta = showWorldMeta;
    if (VitalsWidget)
    {
      VitalsWidget->SetConfiguration(VitalsLayout, VitalsStyle);
    }
    LayoutDirty = true;
  }
}

int UInGameHudScreen::GetChatAnchorY() const noexcept
{
  if (!Theme)
  {
    return 0;
  }
  const int pad = std::max(4, Theme->Padding);
  const int lineH = Theme->FontSizeBody + std::max(4, pad / 2);
  int topY = HotbarRect.H > 0
                 ? HotbarRect.Y - pad - lineH
                 : ViewportH - Theme->HotbarSlotSize -
                       std::max(Theme->HotbarMarginBottom,
                                Theme->FontSizeBody + pad * 3) -
                       lineH;
  if (VitalsWidget && VitalsWidget->IsVisible())
  {
    const int vitalsLeft = VitalsWidget->GetBottomLeftTopY();
    if (vitalsLeft > 0)
    {
      topY = std::min(topY, vitalsLeft - lineH);
    }
    const int vitalsCenter = VitalsWidget->GetBottomCenterTopY();
    if (vitalsCenter > 0 &&
        VitalsWidget->GetEffectiveLayout() == HudVitalsLayout::BottomCenter)
    {
      topY = std::min(topY, vitalsCenter - pad - lineH);
    }
  }
  if (CarryHint && CarryHint->IsVisible())
  {
    topY = std::min(topY, CarryHint->GetBounds().Y - pad - lineH);
  }
  return topY;
}

GuiRect UInGameHudScreen::GetCarryHintBoundsForTest() const noexcept
{
  return CarryHint ? CarryHint->GetBounds() : GuiRect{};
}

GuiRect UInGameHudScreen::GetCoordsBoundsForTest() const noexcept
{
  return CoordsInfo ? CoordsInfo->GetBounds() : GuiRect{};
}

InGameHudStorage UInGameHudScreen::InspectOwnedStorage(const UGuiContext &context,
                                                       const IUHudViewModel *session,
                                                       const IUGuiIconSource *icons) const noexcept
{
  InGameHudStorage out;
  out.present = true;
#if defined(__ANDROID__)
  if (TouchControls)
    return out;
#endif
  if (typeid(*this) != typeid(UInGameHudScreen) || Context != &context ||
      context.GetScreen() == this || !Session || Session != session || Icons != icons ||
      Theme != &context.GetTheme() || !Renderer || Renderer != context.GetRendererPtr() ||
      !Root || Root.get() != RootPanel || typeid(*Root) != typeid(UGuiPanel) ||
      RootPanel->GetTheme() != Theme)
    return out;
  if (PrimarySlots.size() != (HotbarBuilt ? 10 : 0) ||
      SecondarySlots.size() != (HotbarBuilt ? 30 : 0) ||
      (!HotbarBuilt && VitalsBuilt) || (!VitalsBuilt && ModeBadgeBuilt) ||
      (!ModeBadgeBuilt && DebugInfoBuilt))
    return out;

  const auto &children = Root->GetChildren();
  const size_t expected = (HotbarBuilt ? 42 : 0) + (VitalsBuilt ? 1 : 0) +
                          (ModeBadgeBuilt ? 2 : 0) + (DebugInfoBuilt ? 3 : 0);
  if (children.size() != expected)
    return out;
  StlSourceStorage objects, slots, indices, text, callbacks, total;
  out.widgets = 1;
  objects.Add(sizeof(UGuiPanel));
  slots.Buffer(children.capacity(), sizeof(std::unique_ptr<UGuiWidget>));
  size_t next = 0;
  const auto child_matches = [&](const auto *owner) {
    using Widget = std::remove_cv_t<std::remove_pointer_t<decltype(owner)>>;
    const auto &child = children[next++];
    if (!child || child.get() != owner || typeid(*child) != typeid(Widget) ||
        owner->GetTheme() != Theme || !child->GetChildren().empty())
      return false;
    objects.Add(sizeof(Widget));
    slots.Buffer(child->GetChildren().capacity(), sizeof(std::unique_ptr<UGuiWidget>));
    ++out.widgets;
    if constexpr (std::is_base_of_v<UGuiLabel, Widget>)
      text.Text(owner->GetText());
    else if constexpr (std::is_same_v<Widget, UGuiSlot>)
    {
      text.Text(owner->GetLabel());
      text.Text(owner->GetCornerHint());
      text.Text(owner->GetCountHint());
    }
    return true;
  };
  bool known_callbacks = true;
  if (HotbarBuilt)
  {
    for (size_t bar = 0; bar < 4; ++bar)
      for (size_t index = 0; index < 10; ++index)
      {
        const auto *slot = bar == 0 ? PrimarySlots[index] : SecondarySlots[(bar - 1) * 10 + index];
        if (!child_matches(slot))
          return out;
        ++out.slots;
        out.visible_slots += slot->IsVisible();
        const auto select = InspectKnownOwnerCallback<SelectSlotAction>(
            slot->GetOnClick(), this, StlSourceStorage::SupportedProfile());
        const auto drag = InspectKnownOwnerCallback<DragSlotAction>(
            slot->GetOnBeginDrag(), this, StlSourceStorage::SupportedProfile());
        const auto *select_action = slot->GetOnClick().target<SelectSlotAction>();
        const auto *drag_action = slot->GetOnBeginDrag().target<DragSlotAction>();
        known_callbacks &= select.supported && drag.supported && !slot->GetOnActivate() &&
            select_action && select_action->bar == bar && select_action->index == index &&
            drag_action && drag_action->bar == bar && drag_action->index == index;
        out.callbacks += select.present + drag.present;
        callbacks.Add(select.requests);
        callbacks.Add(drag.requests);
      }
    if (!child_matches(Tooltip) || !child_matches(HotbarDivider))
      return out;
  }
  else if (Tooltip || HotbarDivider)
    return out;

  if (VitalsBuilt)
  {
    if (!child_matches(VitalsWidget))
      return out;
  }
  else if (VitalsWidget)
    return out;

  const auto labels_match = [&](bool built, const auto &labels) {
    for (const auto *label : labels)
      if (built ? !child_matches(label) : label != nullptr)
        return false;
    return true;
  };
  if (!labels_match(ModeBadgeBuilt, std::array{ModeBadge, CarryHint}) ||
      !labels_match(DebugInfoBuilt, std::array{WorldNameInfo, VersionInfo, CoordsInfo}))
    return out;
  out.bindings_match = true;
  out.groups = {HotbarBuilt, VitalsBuilt, ModeBadgeBuilt, DebugInfoBuilt};
  indices.Buffer(PrimarySlots.capacity(), sizeof(UGuiSlot *));
  indices.Buffer(SecondarySlots.capacity(), sizeof(UGuiSlot *));
  text.Text(GrabHintKey);
  text.Text(ThrowHintKey);
  out.screen_bytes = sizeof(*this);
  out.widget_bytes = objects.bytes.requested;
  out.children_bytes = slots.bytes.requested;
  out.slot_index_bytes = indices.bytes.requested;
  out.text_bytes = text.bytes.requested;
  out.callback_bytes = callbacks.bytes.requested;
  for (const auto bytes : {out.screen_bytes, out.widget_bytes, out.children_bytes,
                           out.slot_index_bytes, out.text_bytes, out.callback_bytes})
    total.Add(bytes);
  out.requested = total.bytes.requested;
  out.supported = known_callbacks && objects.bytes.supported && slots.bytes.supported &&
                  indices.bytes.supported && text.bytes.supported && callbacks.bytes.supported &&
                  total.bytes.supported;
  return out;
}

bool UInGameHudScreen::PickSlot(int x, int y, SlotAddress &out)
{
  if (!RootPanel || !Theme)
  {
    return false;
  }
  EnsureHotbarWidgets();
  LayoutIfDirty();

  UGuiWidget *hit = RootPanel->HitTest(x, y);
  if (!hit)
  {
    return false;
  }
  for (size_t i = 0; i < PrimarySlots.size(); ++i)
  {
    if (PrimarySlots[i] == hit)
    {
      out.surface = SlotSurface::Hotbar;
      out.bar = 0;
      out.slot = i;
      return true;
    }
  }
  for (size_t i = 0; i < SecondarySlots.size(); ++i)
  {
    UGuiSlot *slot = SecondarySlots[i];
    if (slot && slot == hit && slot->IsVisible())
    {
      out.surface = SlotSurface::Hotbar;
      out.bar = 1 + i / 10;
      out.slot = i % 10;
      return true;
    }
  }
  return false;
}

void UInGameHudScreen::Build(UGuiContext &ctx)
{
  auto panel = std::make_unique<UGuiPanel>(Theme);
  panel->SetDrawBackground(false);
  Renderer = &ctx.GetRenderer();
  RootPanel = panel.get();
  Root = std::move(panel);
  PrimarySlots.clear();
  SecondarySlots.clear();
  HotbarDivider = nullptr;
  Tooltip = ModeBadge = CarryHint = nullptr;
  VitalsWidget = nullptr;
  WorldNameInfo = VersionInfo = CoordsInfo = nullptr;
  HotbarBuilt = VitalsBuilt = ModeBadgeBuilt = DebugInfoBuilt = false;
  LayoutDirty = true;
  LastLayoutW = LastLayoutH = 0;
  LastLayoutOffsetX = LastLayoutOffsetY = 0;
  LastThemeSlotSize = LastThemeFontSize = LastThemePadding = 0;
  LastLayoutBarCount = 0;
  LastSlotSignature = LastIconSignature = LastTooltipSignature = 0;
  SlotsSyncedOnce = IconsSyncedOnce = AnySlotMissingIcon = false;
  TooltipSyncedOnce = false;
  TooltipShowingBanner = false;
  ActiveBannerSeconds = 0.f;
  LastBannerKeyHash = 0;
  BannerInitialized = false;
  LastTooltipPointerX = LastTooltipPointerY = -2;
  LastTooltipGameMode = -1;
  LastTooltipInteractive = InteractivePointer;
  LastWorldNameHash = 0;
  WorldNameCached = CoordsCached = false;
  LastVitalsVisible = false;
  LastVitalsSubmerged = false;
  LastVitalsHasArmor = false;
  LastVitalsEffectCount = 0;
  HotbarRect = {};
  SecondaryLeftEdge = 0;
#if defined(__ANDROID__)
  if (TouchControls)
  {
    TouchControls->Build(RootPanel);
  }
#endif
}

#if defined(__ANDROID__)
void UInGameHudScreen::ConfigureTouchControls(
    UTouchInputBridge *bridge, std::function<void()> onMenu,
    std::function<void()> onInventory, std::function<void()> onConsole,
    std::function<void()> onJumpPress, TouchIsoControlCallbacks isoCallbacks)
{
  TouchControls = std::make_unique<UGuiTouchControls>(
      Theme, bridge, std::move(onMenu), std::move(onInventory),
      std::move(onConsole), std::move(onJumpPress), std::move(isoCallbacks));
}

void UInGameHudScreen::InvalidateTouchControlsLayout()
{
  if (TouchControls)
  {
    TouchControls->InvalidateLayout();
  }
}

bool UInGameHudScreen::RouteTouchMove(int PointerId, int x, int y)
{
  return TouchControls && TouchControls->RouteCapturedMove(PointerId, x, y);
}

void UInGameHudScreen::ReleaseJoystickCapture()
{
  if (TouchControls)
  {
    TouchControls->ReleaseJoystickCapture();
  }
}

void UInGameHudScreen::ReleaseJoystickCaptureForPointer(int pointer_id)
{
  if (TouchControls)
  {
    TouchControls->ReleaseJoystickCaptureForPointer(pointer_id);
  }
}

bool UInGameHudScreen::HitTestTouchControls(int x, int y) const
{
  return TouchControls && TouchControls->HitTestTopRightReserved(x, y);
}

void UInGameHudScreen::RenderTouchControlsOverlay(UGuiContext &ctx, int width,
                                                  int height)
{
  if (!TouchControls)
  {
    return;
  }
  IUGuiRenderer &renderer = ctx.GetRenderer();
  renderer.BeginFrame(width, height);
  TouchControls->RenderOverlay(renderer);
  renderer.EndFrame();
}

void UInGameHudScreen::ReleaseTouchCaptures()
{
  if (TouchControls)
  {
    TouchControls->ReleaseAllCaptures();
  }
}
#endif

void UInGameHudScreen::OnViewportChanged(int width, int height)
{
  const int prevW = ViewportW;
  const int prevH = ViewportH;
  const int prevOx = GetContentOffsetX();
  const int prevOy = GetContentOffsetY();
  UGuiScreenBase::OnViewportChanged(width, height);
  if (ViewportW != prevW || ViewportH != prevH ||
      GetContentOffsetX() != prevOx || GetContentOffsetY() != prevOy)
  {
    LayoutDirty = true;
  }
  LayoutIfDirty();
#if defined(__ANDROID__)
  if (TouchControls)
  {
    TouchControls->Layout(ViewportW, ViewportH, GetContentOffsetX(),
                          GetContentOffsetY());
  }
#endif
}

void UInGameHudScreen::OnMetricsChanged(const GuiMetrics &metrics)
{
  UGuiScreenBase::OnMetricsChanged(metrics);
  LayoutDirty = true;
}

bool UInGameHudScreen::NeedsLayoutRefresh() const
{
  if (!Theme || !Session)
  {
    return false;
  }
  return LayoutDirty || ViewportW != LastLayoutW || ViewportH != LastLayoutH ||
         GetContentOffsetX() != LastLayoutOffsetX ||
         GetContentOffsetY() != LastLayoutOffsetY ||
         Session->GetBarCount() != LastLayoutBarCount ||
         Theme->HotbarSlotSize != LastThemeSlotSize ||
         Theme->FontSizeBody != LastThemeFontSize ||
         Theme->Padding != LastThemePadding;
}

void UInGameHudScreen::LayoutIfDirty()
{
  if (!HotbarBuilt || !NeedsLayoutRefresh())
  {
    return;
  }
  LayoutHotbar();
  LayoutDebugInfo();
  LayoutVitals();
  LayoutModeBadge();
  if (VitalsBuilt && ModeBadgeBuilt && DebugInfoBuilt)
  {
    LastLayoutW = ViewportW;
    LastLayoutH = ViewportH;
    LastLayoutOffsetX = GetContentOffsetX();
    LastLayoutOffsetY = GetContentOffsetY();
    LastLayoutBarCount = Session->GetBarCount();
    LastThemeSlotSize = Theme->HotbarSlotSize;
    LastThemeFontSize = Theme->FontSizeBody;
    LastThemePadding = Theme->Padding;
    LayoutDirty = false;
  }
  ++LayoutPassCount;
}

void UInGameHudScreen::SetPointerPosition(int x, int y)
{
  PointerX = x;
  PointerY = y;
}

void UInGameHudScreen::EnsureHotbarWidgets()
{
  if (HotbarBuilt || !RootPanel || !Session || !Theme)
  {
    return;
  }

  std::array<std::unique_ptr<UGuiWidget>, 42> widgets;
  std::vector<UGuiSlot *> primary, secondary;
  primary.reserve(10);
  secondary.reserve(30);
  for (size_t i = 0; i < 40; ++i)
  {
    auto slot = std::make_unique<UGuiSlot>(Theme);
    const size_t bar = i / 10, index = i % 10;
    slot->SetOnClick(SelectSlotAction{this, bar, index});
    slot->SetOnBeginDrag(DragSlotAction{this, bar, index});
    if (bar == 0)
      slot->SetCornerHint(std::to_string((index + 1) % 10));
    (bar == 0 ? primary : secondary).push_back(slot.get());
    widgets[i] = std::move(slot);
  }

  auto tip = std::make_unique<UGuiLabel>(Theme, "");
  tip->SetTextAlign(GuiTextAlign::Center);
  tip->SetDrawBackground(true);
  tip->SetVisible(false);
  auto *tooltip = tip.get();
  widgets[40] = std::move(tip);

  auto divider = std::make_unique<UGuiPanel>(Theme);
  divider->SetDrawBackground(true);
  auto *hotbar_divider = divider.get();
  widgets[41] = std::move(divider);

  AttachHudGroup(*RootPanel, widgets);
  PrimarySlots = std::move(primary);
  SecondarySlots = std::move(secondary);
  Tooltip = tooltip;
  HotbarDivider = hotbar_divider;
  HotbarBuilt = true;
  LayoutDirty = true;
  LayoutIfDirty();
}

void UInGameHudScreen::LayoutHotbar()
{
  if (!HotbarBuilt || !Theme)
  {
    return;
  }
  const int ox = GetContentOffsetX();
  const int oy = GetContentOffsetY();
  RootPanel->SetBounds({ox, oy, ViewportW, ViewportH});

  const int slotSize = Theme->HotbarSlotSize;
  const int gap = Theme->HotbarSlotGap;
  const int sectionGap = gap * 3 + std::max(2, Theme->BorderThickness * 2);
  const int slotCount = static_cast<int>(PrimarySlots.size());
  const int totalW = slotCount * slotSize + std::max(0, slotCount - 1) * gap +
                     (slotCount > 5 ? sectionGap - gap : 0);
  const int startX = ox + (ViewportW - totalW) / 2;
  // Reserve a separate footer row for version/coordinates at every UI scale.
  const int footer = Theme->FontSizeBody + Theme->Padding * 3;
  const int rowY =
      oy + ViewportH - std::max(Theme->HotbarMarginBottom, footer) - slotSize;
  HotbarRect = {startX, rowY, totalW, slotSize};

  int x = startX;
  for (size_t i = 0; i < PrimarySlots.size(); ++i)
  {
    UGuiSlot *slot = PrimarySlots[i];
    if (slot)
    {
      slot->SetBounds({x, rowY, slotSize, slotSize});
      x += slotSize;
      if (i + 1 < PrimarySlots.size())
      {
        x += (i == 4) ? sectionGap : gap;
      }
    }
  }

  if (HotbarDivider && PrimarySlots.size() > 5 && PrimarySlots[4] &&
      PrimarySlots[5])
  {
    const GuiRect left = PrimarySlots[4]->GetBounds();
    const GuiRect right = PrimarySlots[5]->GetBounds();
    const int mid = (left.X + left.W + right.X) / 2;
    const int divW = std::max(2, Theme->BorderThickness * 2);
    const int divH = slotSize * 3 / 4;
    HotbarDivider->SetVisible(true);
    HotbarDivider->SetBounds(
        {mid - divW / 2, rowY + (slotSize - divH) / 2, divW, divH});
  }
  else if (HotbarDivider)
  {
    HotbarDivider->SetVisible(false);
  }

  const size_t bar_count = Session->GetBarCount();
  SecondaryLeftEdge = ox + ViewportW - Theme->Padding;
  if (bar_count > 1)
  {
    const int cols = static_cast<int>(bar_count - 1);
    SecondaryLeftEdge = ox + ViewportW - Theme->HotbarSecondaryMarginRight -
                        cols * slotSize - std::max(0, cols - 1) * gap -
                        Theme->Padding;
  }

  for (size_t i = 0; i < SecondarySlots.size(); ++i)
  {
    auto *slot = SecondarySlots[i];
    if (!slot)
      continue;
    const size_t bar = 1 + i / 10;
    const int column = int(i / 10), row = int(i % 10);
    slot->SetVisible(bar < bar_count);
    slot->SetBounds({ox + ViewportW - Theme->HotbarSecondaryMarginRight -
                         slotSize - column * (slotSize + gap),
                     oy + ViewportH -
                         std::max(Theme->HotbarSecondaryMarginBottom, footer) -
                         slotSize - row * (slotSize + gap),
                     slotSize, slotSize});
  }

  if (Tooltip && !TooltipShowingBanner)
  {
    Tooltip->SetVisible(false);
  }
}

void UInGameHudScreen::Update(double dt)
{
  if (!RootPanel || !Session || !Theme)
  {
    return;
  }
  EnsureHotbarWidgets();
  EnsureVitalWidgets();
  EnsureModeBadge();
  EnsureDebugInfoWidgets();
  UpdateVitalBars(dt);
  LayoutIfDirty();
  UpdateDebugInfo();
  const size_t slotsSignature = ComputeHudSlotsSignature();
  UpdateSlotData(slotsSignature);
  UpdateModeBadge();
  UpdateTooltips(slotsSignature, dt);
#if defined(__ANDROID__)
  if (TouchControls)
  {
    TouchControls->Layout(ViewportW, ViewportH, GetContentOffsetX(),
                          GetContentOffsetY());
  }
#endif
}

void UInGameHudScreen::EnsureVitalWidgets()
{
  if (VitalsBuilt || !RootPanel || !Theme)
  {
    return;
  }
  std::array<std::unique_ptr<UHudVitalsWidget>, 1> widgets;
  widgets[0] = std::make_unique<UHudVitalsWidget>(Theme);
  widgets[0]->SetConfiguration(VitalsLayout, VitalsStyle);
  widgets[0]->SetVisible(false);
  auto *vitals = widgets[0].get();
  AttachHudGroup(*RootPanel, widgets);
  VitalsWidget = vitals;
  VitalsBuilt = true;
}

void UInGameHudScreen::LayoutVitals()
{
  if (!VitalsBuilt || !Theme || !VitalsWidget)
  {
    return;
  }
  const int line = Theme->FontSizeBody + Theme->Padding;
  const int gap = std::max(2, Theme->Padding / 4);
  const int pad = Theme->Padding;
  const int ox = GetContentOffsetX();
  const int oy = GetContentOffsetY();
  const int topLeftStartY =
      oy + pad + (ShowWorldMeta ? (line + gap) : 0);
  VitalsWidget->ComputeLayout(ox, oy, ViewportW, ViewportH, HotbarRect,
                              SecondaryLeftEdge, topLeftStartY);
}

void UInGameHudScreen::UpdateVitalBars(double dt)
{
  if (!VitalsBuilt || !Session || !VitalsWidget)
  {
    return;
  }
  VitalsWidget->SetLanguage(Context ? Context->GetLanguage()
                                    : UiLanguage::English);
  VitalsWidget->SetConfiguration(VitalsLayout, VitalsStyle);

  const bool survival = Session->GetWorldGameMode() == WorldGameMode::Survival;
  const auto vitals = survival ? Session->GetControlledVitals() : std::nullopt;
  const bool submerged = survival && vitals && Session->IsControlledHeadSubmerged();
  const HudVitalsStatusSnapshot status =
      (survival && vitals) ? Session->QueryHudVitalsStatus()
                           : HudVitalsStatusSnapshot{};

  VitalsWidget->SetVitalsData(survival && vitals.has_value(),
                              vitals ? &*vitals : nullptr, submerged, status,
                              dt);

  const bool vis = VitalsWidget->IsVisible();
  const bool breathShown =
      vis && (submerged || (vitals && vitals->breath < vitals->maxBreath - 0.5f));
  const bool armorShown = vis && vitals && vitals->armor > 0.5f;
  const size_t effects = vis ? status.EffectCount : 0;
  if (vis != LastVitalsVisible || breathShown != LastVitalsSubmerged ||
      armorShown != LastVitalsHasArmor || effects != LastVitalsEffectCount)
  {
    LastVitalsVisible = vis;
    LastVitalsSubmerged = breathShown;
    LastVitalsHasArmor = armorShown;
    LastVitalsEffectCount = effects;
    LayoutDirty = true;
  }
}

} // namespace cutum
