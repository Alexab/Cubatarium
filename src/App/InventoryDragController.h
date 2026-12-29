#ifndef INVENTORY_DRAG_CONTROLLER_H
#define INVENTORY_DRAG_CONTROLLER_H

#include "Game/Inventory/SlotInteraction.h"
#include "Gui/Core/GuiTypes.h"

namespace cutum
{

class UOverlayManager;
class UGameSession;
class UWorld;
class IUGuiIconSource;
class UGuiContext;

/// Resolves inventory drop targets, finishes drag/pointer gestures, and draws
/// the cursor drag ghost across HUD, player window, and creative palette
/// (extracted from UApplication).
class UInventoryDragController
{
public:
  void SetCursorPosition(int x, int y) noexcept
  {
    CursorX = x;
    CursorY = y;
  }
  int GetCursorX() const noexcept { return CursorX; }
  int GetCursorY() const noexcept { return CursorY; }

  bool ResolveSlotAt(int x, int y, SlotAddress &out,
                     const UOverlayManager &overlays,
                     const UGameSession *session, const UWorld *world) const;

  void FinishPointerGesture(const GuiMouseEvent &event,
                            UOverlayManager &overlays, UGameSession *session,
                            const UWorld *world) const;

  void DrawDragGhost(const UGameSession *session, IUGuiIconSource *icons,
                     UGuiContext *gui, int width, int height) const;

private:
  int CursorX{0};
  int CursorY{0};
};

} // namespace cutum

#endif // INVENTORY_DRAG_CONTROLLER_H
