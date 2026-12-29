#ifndef IU_APPLICATION_STATE_H
#define IU_APPLICATION_STATE_H

#include "App/Settings/AppState.h"
#include "Gui/Core/GuiTypes.h"
#include <string>

struct GLFWwindow;

namespace cutum
{

class UWorld;
class UGeometryEngine;
class UGuiContext;
class UGameSession;
class UMainMenuScreen;
class UWorldProgressScreen;
class IUGuiMenuHost;
class UOverlayManager;
class UInventoryDragController;
class UScreenNavigator;
struct UiSettings;

enum class MenuSubview
{
  Main,
  Settings,
  WorldSettings,
  LoadWorld,
  NewWorld
};

/// Narrow state and navigation contract exposed by UApplication to
/// UScreenNavigator and UInputRouter (eliminating friend access).
class IUApplicationState
{
public:
  virtual ~IUApplicationState() = default;

  virtual AppState GetState() const = 0;
  virtual void SetState(AppState state) = 0;
  virtual bool HasWorldSession() const = 0;
  virtual MenuSubview GetMenuSubview() const = 0;
  virtual void SetMenuSubview(MenuSubview subview) = 0;

  virtual bool IsFreeCursor() const = 0;
  virtual void SetFreeCursor(bool freeCursor) = 0;

  virtual UWorld *GetWorldPtr() const = 0;
  virtual UGeometryEngine *GetGeometryPtr() const = 0;
  virtual UGuiContext *GetGuiPtr() const = 0;
  virtual UGameSession *GetGameSessionPtr() const = 0;
  virtual GLFWwindow *GetWindowPtr() const = 0;
  virtual IUGuiMenuHost *GetMenuHost() = 0;

  virtual UOverlayManager &GetOverlays() = 0;
  virtual const UOverlayManager &GetOverlays() const = 0;
  virtual UInventoryDragController &GetDragController() = 0;
  virtual UScreenNavigator &GetScreenNavigator() = 0;
  virtual const UiSettings &GetUiSettings() const = 0;

  virtual UWorldProgressScreen *GetProgressScreen() const = 0;
  virtual void SetProgressScreen(UWorldProgressScreen *screen) = 0;
  virtual UMainMenuScreen *GetMainMenuScreen() const = 0;
  virtual void SetMainMenuScreen(UMainMenuScreen *screen) = 0;

  virtual void SyncCursorVisibility() = 0;
  virtual void ClearGameplayKeyboard() = 0;
  virtual void RecaptureMouseForLook() = 0;
  virtual void OpenMenuFromGame() = 0;
  virtual void ToggleItemLab() = 0;
  virtual void OpenCraftingScreen() = 0;
  virtual void RequestEnterGame() = 0;
  virtual void ScheduleReturnToMainMenu() = 0;
  virtual void ScheduleShowMainMenu() = 0;
  virtual bool TryRouteInGameOverlay(const GuiMouseEvent &event,
                                     bool pressed) = 0;
  virtual void FinishInventoryPointerGesture(const GuiMouseEvent &event) = 0;
};

} // namespace cutum

#endif // IU_APPLICATION_STATE_H
