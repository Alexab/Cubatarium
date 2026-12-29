#ifndef INPUTROUTER_H
#define INPUTROUTER_H

#include "Gui/Core/GuiTypes.h"

namespace cutum
{

class IUApplicationState;

enum class PlayerItemAction
{
  Grab,
  BeginThrow,
  ReleaseThrow,
  CancelThrow,
  DropOne
};

/// GLFW input routing (extracted from UApplication).
class UInputRouter
{
public:
  static bool RouteItemAction(IUApplicationState &app, PlayerItemAction action);
  static void ToggleInventory(IUApplicationState &app);
  static bool RoutePhysicalActions(IUApplicationState &app, int key,
                                   int action);
  static GuiKeyEvent MakeGuiKeyEvent(int key, int action, int mods);

  bool RouteKey(IUApplicationState &app, int key, int action, int mods);
  bool RouteChar(IUApplicationState &app, unsigned int codepoint);
  bool RouteMouseButton(IUApplicationState &app, int button, bool pressed,
                        int x, int y, int pointer_id);
  bool RouteMouseMove(IUApplicationState &app, int x, int y, int pointer_id);
  bool RouteScroll(IUApplicationState &app, double xoffset, double yoffset,
                   int mouse_x, int mouse_y);
};

} // namespace cutum

#endif
