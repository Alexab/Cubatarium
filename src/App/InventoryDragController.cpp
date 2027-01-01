#include "App/InventoryDragController.h"

#include "App/OverlayManager.h"
#include "Creatures/Core/Creature.h"
#include "Game/GameSession.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Interfaces/IUGuiIconSource.h"
#include "Gui/Screens/CharacterSheetScreen.h"
#include "Gui/Screens/CreativePaletteScreen.h"
#include "Gui/Screens/InGameHudScreen.h"
#include "Gui/Screens/PlayerWindowScreen.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiSlot.h"
#include "Gui/Widgets/GuiWidget.h"
#include "World/Core/World.h"

#include <cstdio>

namespace cutum
{

bool UInventoryDragController::ResolveSlotAt(int x, int y, SlotAddress &out,
                                             const UOverlayManager &overlays,
                                             const UGameSession *session,
                                             const UWorld *world) const
{
  const bool paletteOpen = overlays.IsOpen(OverlayId::Palette);
  const bool sheetOpen = overlays.IsOpen(OverlayId::CharacterSheet);

  if ((paletteOpen || sheetOpen) && overlays.PlayerWindow() &&
      overlays.PlayerWindow()->PickHotbarSlot(x, y, out))
  {
    return true;
  }
  if (paletteOpen && overlays.Palette() &&
      overlays.Palette()->PickHotbarStrip(x, y, out))
  {
    return true;
  }
  if (overlays.Hud() && !paletteOpen && !sheetOpen &&
      overlays.Hud()->PickSlot(x, y, out))
  {
    return true;
  }
  if (sheetOpen && overlays.CharacterSheet())
  {
    auto *sheet = overlays.CharacterSheet();
    size_t bagSlot = 0;
    if (sheet->PickBackpackSlot(x, y, bagSlot))
    {
      out = {};
      out.surface = SlotSurface::Hotbar;
      out.bar = bagSlot / 10;
      out.slot = bagSlot % 10;
      return true;
    }
    size_t armorSlot = 0;
    if (sheet->PickArmorSlot(x, y, armorSlot))
    {
      out = SlotAddress{};
      out.surface = SlotSurface::CharacterArmor;
      out.slot = armorSlot;
      return true;
    }
    if (sheet->PickOffhandSlot(x, y))
    {
      out = SlotAddress{};
      out.surface = SlotSurface::CharacterOffhand;
      return true;
    }
    if (sheet->PickDoll(x, y))
    {
      out = SlotAddress{};
      out.surface = SlotSurface::CharacterDoll;
      return true;
    }
    if (sheet->PickMainSlot(x, y) && session)
    {
      out = SlotAddress{};
      out.surface = SlotSurface::Hotbar;
      out.bar = world && world->GetControlledCreature()
                    ? world->GetControlledCreature()
                          ->GetInventory()
                          .GetActiveBarIndex()
                    : 0;
      out.slot = session->GetSelectedSlot(out.bar);
      return true;
    }
  }
  if (paletteOpen && overlays.Palette() &&
      overlays.Palette()->PickGridSlot(x, y, out))
  {
    return true;
  }
  return false;
}

void UInventoryDragController::FinishPointerGesture(
    const GuiMouseEvent &event, UOverlayManager &overlays,
    UGameSession *session, const UWorld *world) const
{
  const int pointerIndex = overlays.NormalizePointer(event.PointerId);

#if defined(__ANDROID__)
  if (overlays.GetCapture(pointerIndex) == OverlayPointerCapture::Hud)
  {
    auto *widget = overlays.GetHudTouch(pointerIndex);
    overlays.SetHudTouch(pointerIndex, nullptr);
    overlays.SetCapture(pointerIndex, OverlayPointerCapture::None);
    if (widget)
    {
      widget->OnMouseUp(event);
    }
    return;
  }
#endif
  const bool completedDrag = session && session->IsDragging();
  SlotAddress releaseTarget;
  const bool sameSource =
      completedDrag &&
      ResolveSlotAt(event.X, event.Y, releaseTarget, overlays, session,
                    world) &&
      (releaseTarget.surface == session->GetDrag().source.surface &&
       releaseTarget.bar == session->GetDrag().source.bar &&
       releaseTarget.slot == session->GetDrag().source.slot);
  UGuiWidget *pressed = overlays.GetPressedWidget();
  const bool buttonAction = dynamic_cast<UGuiButton *>(pressed) != nullptr;
  if (completedDrag && !sameSource && !buttonAction)
  {
    SlotAddress target;
    if (ResolveSlotAt(event.X, event.Y, target, overlays, session, world))
    {
      if (!session->DropOnSlot(
              target, event.Button == GuiMouseButton::Right ? 1 : -1))
      {
        session->CancelDrag();
        session->ClearPendingAssignment();
      }
    }
    else
    {
      session->CancelDrag();
    }
  }

  if (pressed)
  {
    if (completedDrag && !sameSource)
    {
      if (auto *slot = dynamic_cast<UGuiSlot *>(pressed))
      {
        slot->ClearPressState();
      }
    }
    pressed->OnMouseUp(event);
    if (sameSource && session && session->IsDragging())
    {
      session->CancelDrag();
    }
    if (auto *slot = dynamic_cast<UGuiSlot *>(pressed))
    {
      slot->ClearPressState();
    }
  }
  else
  {
    overlays.RouteCapturedUpFallback(event, pointerIndex);
  }

  const bool wasCrafting =
      overlays.GetCapture(pointerIndex) == OverlayPointerCapture::Crafting;
  const bool wasWorldGen =
      overlays.GetCapture(pointerIndex) == OverlayPointerCapture::WorldGen;
  overlays.SetCapture(pointerIndex, OverlayPointerCapture::None);
  overlays.SetPressedWidget(nullptr);
  overlays.SyncPointerPressedAfterRelease(wasCrafting, wasWorldGen);
}

void UInventoryDragController::DrawDragGhost(const UGameSession *session,
                                             IUGuiIconSource *icons,
                                             UGuiContext *gui, int width,
                                             int height) const
{
  if (!session || !session->IsDragging() || !icons || !gui)
  {
    return;
  }
  const DragState &drag = session->GetDrag();
  if (drag.entry.empty)
  {
    return;
  }
  const GLuint tex = icons->GetEntryIcon(drag.entry);
  if (tex == 0)
  {
    return;
  }
  const GuiTheme &theme = gui->GetTheme();
  const int size = theme.HotbarSlotSize;
  const GuiRect rect{CursorX - size / 2, CursorY - size / 2, size, size};
  IUGuiRenderer &renderer = gui->GetRenderer();
  renderer.BeginFrame(width, height);
  renderer.DrawTexturedRect(rect, tex);
  if (drag.entry.broken)
  {
    renderer.DrawFilledRect(rect, glm::vec4(0.85f, 0.12f, 0.1f, 0.45f));
  }
  if (!drag.entry.IsCatalogReference() && drag.entry.count > 1)
  {
    char countBuf[16];
    std::snprintf(countBuf, sizeof(countBuf), "%d", drag.entry.count);
    const std::string countText(countBuf);
    const int textW = renderer.MeasureTextWidth(countText);
    const int textH = renderer.MeasureTextHeight(countText);
    const int tx = rect.X + rect.W - textW - 3;
    const int ty = rect.Y + rect.H - textH - 4;
    renderer.DrawFilledRect({tx - 1, ty, textW + 2, textH},
                            glm::vec4(0.f, 0.f, 0.f, 0.72f));
    renderer.DrawText(countText, tx, ty, theme.TextPrimary);
  }
  renderer.EndFrame();
}

} // namespace cutum
