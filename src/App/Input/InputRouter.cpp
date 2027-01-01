#include "App/Input/InputRouter.h"

#include "App/IUApplicationState.h"
#include "App/Input/PlayerBindings.h"
#include "App/InventoryDragController.h"
#include "App/Navigation/ScreenNavigator.h"
#include "App/OverlayManager.h"
#include "App/Settings/AppState.h"
#include "App/Settings/UiSettings.h"
#include "Creatures/Core/Creature.h"
#include "Game/GameSession.h"
#include "Game/Inventory/HotbarInput.h"
#include "Game/Inventory/SlotInteraction.h"
#include "Game/ModePolicy.h"
#include "Game/WorldGameMode.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Screens/CharacterSheetScreen.h"
#include "Gui/Screens/ConsoleScreen.h"
#include "Gui/Screens/CraftingScreen.h"
#include "Gui/Screens/CreativePaletteScreen.h"
#include "Gui/Screens/InGameHudScreen.h"
#include "Gui/Screens/MainMenuScreen.h"
#include "Gui/Screens/WorldGenPaletteScreen.h"
#include "Gui/Widgets/GuiPopupMenu.h"
#include "Gui/Widgets/GuiWidget.h"
#include "Render/Camera/Camera.h"
#include "Render/Engine/GeometryEngine.h"
#include "World/Core/World.h"
#include "World/Items/WorldItemSystem.h"
#ifndef __ANDROID__
#include "App/Platform/CursorCapture.h"
#include "App/Platform/WindowManager.h"
#include <GLFW/glfw3.h>
#else
#include "Core/Platform/GlfwKeyCompat.h"
#endif

namespace cutum
{

namespace
{

#ifndef __ANDROID__
UWindowManager *GetWindowManager(GLFWwindow *window)
{
  if (!window)
  {
    return nullptr;
  }
  return static_cast<UWindowManager *>(glfwGetWindowUserPointer(window));
}
#endif

bool KeyNameIs(const std::string &name, int glfwKey)
{
  return glfwKey >= 0 && PlayerBindings::KeyCode(name) == glfwKey;
}

bool RouteInGameHotbarKey(IUApplicationState &app, int key, int mods,
                          const GuiKeyEvent &event)
{
  auto *session = app.GetGameSessionPtr();
  const int hotbarSlot = PrimaryHotbarIndexFromGlfwKey(key);
  if (hotbarSlot < 0 || !session)
  {
    return false;
  }
  if ((mods & GLFW_MOD_ALT) != 0)
  {
    return true;
  }
  auto &overlays = app.GetOverlays();
  if (overlays.IsOpen(OverlayId::CharacterSheet) && overlays.CharacterSheet())
  {
    if (overlays.CharacterSheet()->IsEditingText())
    {
      return app.GetGuiPtr()->RouteKey(event);
    }
    size_t source = 0;
    const auto &drag = app.GetDragController();
    if (overlays.CharacterSheet()->PickBackpackSlot(drag.GetCursorX(),
                                                    drag.GetCursorY(), source))
    {
      const auto entry = session->GetHotbarEntryRef(source / 10, source % 10);
      SlotAddress from;
      from.surface = SlotSurface::Hotbar;
      from.bar = source / 10;
      from.slot = source % 10;
      SlotAddress to;
      to.surface = SlotSurface::Hotbar;
      to.bar = session->GetActiveHotbarRow();
      to.slot = static_cast<size_t>(hotbarSlot);
      session->BeginDragFromSlot(from, entry);
      session->DropOnSlot(to);
      return true;
    }
  }
  session->OnPrimaryHotbarKey(hotbarSlot);
  return true;
}

bool RouteInGamePressKey(IUApplicationState &app, int key, int mods,
                         const GuiKeyEvent &event)
{
  auto &overlays = app.GetOverlays();
  auto *world = app.GetWorldPtr();
  auto *geometry = app.GetGeometryPtr();
  auto *session = app.GetGameSessionPtr();
  const UiSettings &ui = app.GetUiSettings();

  if (key == GLFW_KEY_ESCAPE)
  {
    // If spectating after a non-Hardcore Survival death, Esc brings back the
    // DeathScreen so the player can respawn instead of being soft-locked (S-3).
    if (overlays.IsDeathSpectating() && world && world->IsPlayerDead() &&
        !world->IsHardcoreDead())
    {
      overlays.SetDeathSpectating(false);
      bool syncCursor = false;
      overlays.UpdateDeathOverlay(world, syncCursor);
      app.ClearGameplayKeyboard();
      app.SyncCursorVisibility();
      return true;
    }
    if (overlays.IsOpen(OverlayId::Death))
    {
      app.OpenMenuFromGame();
      return true;
    }
    const OverlayEscapeResult escape = overlays.HandleEscapeKey();
    if (escape.ClearGameplayKeys)
    {
      app.ClearGameplayKeyboard();
    }
    if (escape.ClearGuiInput && app.GetGuiPtr())
    {
      app.GetGuiPtr()->ClearInputState();
    }
    if (escape.SyncCursor)
    {
      app.SyncCursorVisibility();
    }
    if (escape.OpenMainMenu)
    {
      app.OpenMenuFromGame();
    }
    return true;
  }

  const bool consoleOpen = overlays.IsOpen(OverlayId::Console);
  if (!consoleOpen && key == GLFW_KEY_LEFT_ALT)
  {
#ifndef __ANDROID__
    const bool nextFree = !app.IsFreeCursor();
    app.SetFreeCursor(nextFree);
    if (nextFree)
    {
      if (geometry)
      {
        geometry->ShowTransientMessage(
            app.GetGuiPtr()->Tr("Free cursor | Alt to resume mouse look"),
            2.5f);
      }
      if (auto *wm = GetWindowManager(app.GetWindowPtr()))
      {
        wm->ResetGameplayMouseCapture();
      }
      if (world && app.GetWindowPtr())
      {
        double x = 0.0;
        double y = 0.0;
        glfwGetCursorPos(app.GetWindowPtr(), &x, &y);
        double fbX = x;
        double fbY = y;
        CursorWindowToFramebuffer(app.GetWindowPtr(), x, y, fbX, fbY);
        if (auto camera = world->GetCurrentUserCamera())
        {
          camera->ResetMouseMove(fbX, fbY);
        }
      }
    }
    else
    {
      app.RecaptureMouseForLook();
    }
    app.SyncCursorVisibility();
#endif
    return true;
  }

  // DeathScreen blocks all other in-game hotkeys & overlays (closes Hardcore bypass S-5).
  if (overlays.IsOpen(OverlayId::Death))
  {
    return true;
  }

  if (!consoleOpen && key == GLFW_KEY_F1)
  {
    overlays.ToggleControlsHelp();
    return true;
  }

  // Open Console/Chat only when closed: never close while typing inside so
  // physical 'grave' ('Ё'/'ё' on Russian layout), 'T', and '/' type normally!
  if (!consoleOpen && KeyNameIs(ui.ConsoleKey, key))
  {
    bool clearKeys = false;
    overlays.ToggleConsole(app.GetGuiPtr(), clearKeys);
    if (clearKeys)
    {
      app.ClearGameplayKeyboard();
    }
    app.SyncCursorVisibility();
    return true;
  }

  if (!consoleOpen && KeyNameIs(ui.ChatKey, key))
  {
    bool clearKeys = false;
    overlays.OpenConsoleWithPrefix(app.GetGuiPtr(), "", true, clearKeys);
    if (clearKeys)
    {
      app.ClearGameplayKeyboard();
    }
    app.SyncCursorVisibility();
    return true;
  }

  if (!consoleOpen && key == GLFW_KEY_SLASH)
  {
    bool clearKeys = false;
    overlays.OpenConsoleWithPrefix(app.GetGuiPtr(), "/", true, clearKeys);
    if (clearKeys)
    {
      app.ClearGameplayKeyboard();
    }
    app.SyncCursorVisibility();
    return true;
  }

  if (!consoleOpen && key == GLFW_KEY_F5 && world)
  {
    if (auto cam = world->GetCurrentUserCamera())
    {
      cam->CyclePerspective();
      if (geometry)
      {
        geometry->ShowTransientMessage(cam->GetViewController().ViewLabel(*cam),
                                       1.5);
      }
    }
    return true;
  }

  if (!consoleOpen && world && (key == GLFW_KEY_Q || key == GLFW_KEY_E))
  {
    if (auto cam = world->GetCurrentUserCamera())
    {
      bool assigned = false;
      for (const auto &binding : PlayerBindings::Bindings)
      {
        if (binding.key != &UiSettings::DropKey &&
            KeyNameIs(ui.*binding.key, key))
        {
          assigned = true;
        }
      }
      if (cam->IsIsometricProjection() && !assigned)
      {
        cam->SnapIsoCameraYaw(key == GLFW_KEY_Q ? -1 : 1);
        return true;
      }
    }
  }

  if (KeyNameIs(ui.DropKey, key) &&
      UInputRouter::RouteItemAction(app, PlayerItemAction::DropOne))
  {
    return true;
  }

  if (!consoleOpen && KeyNameIs(ui.PaletteKey, key))
  {
    if (session && world &&
        ModePolicy::AllowsCreativePalette(world->GetGameMode()))
    {
      session->OpenPlayerWindow(4);
    }
    else if (geometry)
    {
      geometry->ShowTransientMessage(
          app.GetGuiPtr()
              ? app.GetGuiPtr()->Tr("Catalog is available in Creative")
              : "Catalog is available in Creative",
          2.f);
    }
    return true;
  }

  if (!consoleOpen && KeyNameIs(ui.CraftKey, key))
  {
    app.OpenCraftingScreen();
    return true;
  }

  if (!consoleOpen && KeyNameIs(ui.InventoryKey, key))
  {
    UInputRouter::ToggleInventory(app);
    return true;
  }

  if (!consoleOpen && KeyNameIs(ui.WorldGenKey, key))
  {
    if (!overlays.IsOpen(OverlayId::WorldGen) && world &&
        !ModePolicy::AllowsWorldDebugKeys(world->GetGameMode(), ui.DebugTools))
    {
      if (geometry)
      {
        geometry->ShowTransientMessage(
            app.GetGuiPtr()
                ? app.GetGuiPtr()->Tr("World generation is Creative-only")
                : "World generation is Creative-only",
            2.f);
      }
      return true;
    }
    if (overlays.IsOpen(OverlayId::WorldGen))
    {
      overlays.CloseOverlay(OverlayId::WorldGen);
      app.GetGuiPtr()->ClearInputState();
    }
    else
    {
      overlays.OpenWorldGen();
    }
    app.SyncCursorVisibility();
    return true;
  }

  if (!consoleOpen && KeyNameIs(ui.CharacterKey, key))
  {
    overlays.ToggleCharacterSheet(app.GetGuiPtr());
    app.SyncCursorVisibility();
    return true;
  }

  if (consoleOpen && (key == GLFW_KEY_ENTER || key == GLFW_KEY_KP_ENTER) &&
      overlays.Console())
  {
    const bool closeAfter = overlays.Console()->ShouldCloseAfterSubmit();
    overlays.Console()->SubmitCommand();
    if (closeAfter)
    {
      overlays.CloseOverlay(OverlayId::Console);
      app.GetGuiPtr()->ClearInputState();
      app.ClearGameplayKeyboard();
      app.SyncCursorVisibility();
    }
    return true;
  }

  if (!consoleOpen && RouteInGameHotbarKey(app, key, mods, event))
  {
    return true;
  }
  return false;
}

bool RouteMainMenuEscape(IUApplicationState &app)
{
  if (app.GetProgressScreen())
  {
    app.ScheduleShowMainMenu();
    return true;
  }
  if (auto *menu = app.GetMainMenuScreen();
      menu && menu->IsQuitConfirmationVisible())
  {
    menu->ShowQuitConfirmation(false);
    return true;
  }
  if (app.GetMenuSubview() != MenuSubview::Main)
  {
    if (auto *screen =
            app.GetGuiPtr() ? app.GetGuiPtr()->GetScreen() : nullptr)
    {
      if (screen->OnCancelRequested())
      {
        return true;
      }
    }
    app.GetScreenNavigator().ShowMainMenu();
    return true;
  }
  if (app.HasWorldSession())
  {
    app.RequestEnterGame();
    return true;
  }
  if (auto *menu = app.GetMainMenuScreen())
  {
    menu->ShowQuitConfirmation(true);
    return true;
  }
  return false;
}

} // namespace

GuiKeyEvent UInputRouter::MakeGuiKeyEvent(int key, int action, int mods)
{
  GuiKeyEvent event;
  event.KeyCode = key;
  event.Action = action == GLFW_REPEAT
                     ? GuiKeyAction::Repeat
                     : (action == GLFW_PRESS ? GuiKeyAction::Press
                                             : GuiKeyAction::Release);
  event.Mods = mods;
  return event;
}

bool UInputRouter::RouteItemAction(IUApplicationState &app,
                                   PlayerItemAction action)
{
  auto *world = app.GetWorldPtr();
  if (app.GetState() != AppState::InGame || !world)
  {
    return false;
  }
  auto *actor = world->GetControlledCreature();
  if (!actor)
  {
    return false;
  }
  auto &physics = world->GetItemSystem();
  auto *session = app.GetGameSessionPtr();
  const bool blocked = app.GetOverlays().IsAnyOpen() || world->IsPlayerDead() ||
                       (session && session->IsDragging());
  if (action == PlayerItemAction::CancelThrow ||
      action == PlayerItemAction::ReleaseThrow)
  {
    if (actor->ThrowCharge <= 0)
    {
      return false;
    }
    PlayerAimRay aim;
    if (action == PlayerItemAction::ReleaseThrow && !blocked &&
        world->GetPlayerAimRay(aim))
    {
      physics.Release(*world, *actor, world->GetPlayerAimDirectionFromEye(aim));
    }
    else
    {
      physics.CancelCharge(*actor);
    }
    return true;
  }
  if (blocked)
  {
    return false;
  }
  if (action == PlayerItemAction::DropOne)
  {
    if (!session)
    {
      return false;
    }
    session->DiscardInventory();
    return true;
  }
  PlayerAimRay aim;
  if (!world->GetPlayerAimRay(aim))
  {
    return false;
  }
  std::string reason;
  const bool ok = action == PlayerItemAction::Grab
                      ? physics.Grab(*world, *actor, aim, reason)
                      : physics.BeginThrow(*world, *actor, reason);
  if (!ok && app.GetGeometryPtr())
  {
    app.GetGeometryPtr()->ShowTransientMessage(reason, 2.f);
  }
  return true;
}

bool UInputRouter::RoutePhysicalActions(IUApplicationState &app, int key,
                                        int action)
{
  const UiSettings &ui = app.GetUiSettings();
  if (key == GLFW_KEY_ESCAPE && action == GLFW_PRESS)
  {
    return RouteItemAction(app, PlayerItemAction::CancelThrow);
  }
  if (KeyNameIs(ui.ThrowKey, key) && action != GLFW_REPEAT)
  {
    return RouteItemAction(app, action == GLFW_PRESS
                                    ? PlayerItemAction::BeginThrow
                                    : PlayerItemAction::ReleaseThrow);
  }
  if (action == GLFW_PRESS && KeyNameIs(ui.GrabKey, key))
  {
    return RouteItemAction(app, PlayerItemAction::Grab);
  }
  return false;
}

void UInputRouter::ToggleInventory(IUApplicationState &app)
{
  auto &overlays = app.GetOverlays();
  if (app.GetState() != AppState::InGame ||
      overlays.IsOpen(OverlayId::Console) ||
      overlays.IsOpen(OverlayId::Death) ||
      overlays.IsOpen(OverlayId::ItemLab))
  {
    return;
  }
  if (overlays.IsOpen(OverlayId::CharacterSheet) ||
      overlays.IsOpen(OverlayId::Palette))
  {
    overlays.CloseOverlay(OverlayId::CharacterSheet);
    overlays.CloseOverlay(OverlayId::Palette);
    app.SyncCursorVisibility();
  }
  else if (auto *session = app.GetGameSessionPtr();
           session && app.GetWorldPtr())
  {
    RouteItemAction(app, PlayerItemAction::CancelThrow);
    session->OpenPlayerWindow(
        app.GetWorldPtr()->GetGameMode() == WorldGameMode::Creative ? 4 : 0);
  }
  app.GetGuiPtr()->ClearInputState();
}

bool UInputRouter::RouteKey(IUApplicationState &app, int key, int action,
                            int mods)
{
  const GuiKeyEvent event = MakeGuiKeyEvent(key, action, mods);
  auto &overlays = app.GetOverlays();
  auto *world = app.GetWorldPtr();

  if (app.GetState() == AppState::InGame && action == GLFW_PRESS &&
      key == GLFW_KEY_F8 && (mods & GLFW_MOD_CONTROL) != 0)
  {
    if (overlays.IsOpen(OverlayId::ItemLab) ||
        (world && ModePolicy::AllowsWorldDebugKeys(
                      world->GetGameMode(), app.GetUiSettings().DebugTools)))
    {
      app.ToggleItemLab();
    }
    return true;
  }
  if (overlays.IsOpen(OverlayId::ItemLab))
  {
    if (action == GLFW_PRESS && key == GLFW_KEY_ESCAPE)
    {
      app.ToggleItemLab();
    }
    else
    {
      app.GetGuiPtr()->RouteKey(event);
    }
    return true;
  }
  if (key != GLFW_KEY_ESCAPE && overlays.IsOpen(OverlayId::CharacterSheet) &&
      overlays.CharacterSheet() && overlays.CharacterSheet()->IsSearchFocused())
  {
    overlays.CharacterSheet()->RouteTextKey(event);
    return true;
  }
  if (key != GLFW_KEY_ESCAPE && overlays.IsOpen(OverlayId::Crafting) &&
      overlays.Crafting() && overlays.Crafting()->IsSearchFocused())
  {
    overlays.Crafting()->RouteTextKey(event);
    return true;
  }
  if (key != GLFW_KEY_ESCAPE && overlays.IsOpen(OverlayId::Palette) &&
      overlays.Palette() && overlays.Palette()->IsSearchFocused())
  {
    overlays.Palette()->RouteTextKey(event);
    return true;
  }
  if (world && world->IsHardcoreDead() && !overlays.IsOpen(OverlayId::Death))
  {
    if (action == GLFW_PRESS && key == GLFW_KEY_ESCAPE)
    {
      app.ScheduleReturnToMainMenu();
      return true;
    }
    const bool spectatorCameraKey =
        key == GLFW_KEY_W || key == GLFW_KEY_A || key == GLFW_KEY_S ||
        key == GLFW_KEY_D || key == GLFW_KEY_SPACE ||
        key == GLFW_KEY_LEFT_CONTROL || key == GLFW_KEY_LEFT_SHIFT ||
        key == GLFW_KEY_RIGHT_SHIFT;
    return !spectatorCameraKey;
  }

  if (RoutePhysicalActions(app, key, action))
  {
    return true;
  }
  if (action == GLFW_PRESS && app.GetState() == AppState::InGame &&
      RouteInGamePressKey(app, key, mods, event))
  {
    return true;
  }
  if (action == GLFW_PRESS && app.GetState() == AppState::MainMenu &&
      key == GLFW_KEY_ESCAPE && RouteMainMenuEscape(app))
  {
    return true;
  }
  if (app.GetState() == AppState::InGame &&
      overlays.IsOpen(OverlayId::Console) && overlays.Console())
  {
    // Clear stale toggle-char suppression on subsequent key presses so dead
    // keys never swallow the first character typed into the console.
    if (action == GLFW_PRESS)
    {
      overlays.SetSuppressConsoleToggleChar(false);
    }
    overlays.Console()->RouteKey(event);
    return true;
  }
  return app.GetGuiPtr()->RouteKey(event);
}

bool UInputRouter::RouteChar(IUApplicationState &app, unsigned int codepoint)
{
  auto &overlays = app.GetOverlays();
  if (overlays.IsOpen(OverlayId::ItemLab))
  {
    app.GetGuiPtr()->RouteChar(GuiCharEvent{codepoint});
    return true;
  }
  if (app.GetState() == AppState::InGame &&
      overlays.IsOpen(OverlayId::Console) && overlays.Console())
  {
    if (overlays.IsSuppressConsoleToggleChar())
    {
      overlays.SetSuppressConsoleToggleChar(false);
      return true;
    }
    overlays.Console()->RouteChar(GuiCharEvent{codepoint});
    return true;
  }
  if (overlays.IsOpen(OverlayId::CharacterSheet) && overlays.CharacterSheet() &&
      overlays.CharacterSheet()->IsSearchFocused())
  {
    return overlays.CharacterSheet()->RouteTextChar(GuiCharEvent{codepoint});
  }
  if (overlays.IsOpen(OverlayId::Crafting) && overlays.Crafting() &&
      overlays.Crafting()->IsSearchFocused())
  {
    return overlays.Crafting()->RouteTextChar(GuiCharEvent{codepoint});
  }
  if (overlays.IsOpen(OverlayId::Palette) && overlays.Palette() &&
      overlays.Palette()->IsSearchFocused())
  {
    return overlays.Palette()->RouteTextChar(GuiCharEvent{codepoint});
  }
  overlays.SetSuppressConsoleToggleChar(false);
  return app.GetGuiPtr()->RouteChar(GuiCharEvent{codepoint});
}

bool UInputRouter::RouteMouseButton(IUApplicationState &app, int button,
                                    bool pressed, int x, int y, int pointer_id)
{
  GuiMouseEvent event;
  event.X = x;
  event.Y = y;
  event.PointerId = pointer_id;
  event.Button = button == GLFW_MOUSE_BUTTON_RIGHT    ? GuiMouseButton::Right
                 : button == GLFW_MOUSE_BUTTON_MIDDLE ? GuiMouseButton::Middle
                                                      : GuiMouseButton::Left;
  event.Pressed = pressed;
  auto &overlays = app.GetOverlays();
  if (overlays.IsOpen(OverlayId::ItemLab))
  {
    if (pressed)
    {
      app.GetGuiPtr()->RouteMouseDown(event);
    }
    else
    {
      app.GetGuiPtr()->RouteMouseUp(event);
    }
    return true;
  }
#ifndef __ANDROID__
  if (auto *win = app.GetWindowPtr())
  {
    if (glfwGetKey(win, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
        glfwGetKey(win, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS)
    {
      event.Mods |= GLFW_MOD_SHIFT;
    }
    if (glfwGetKey(win, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS ||
        glfwGetKey(win, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS)
    {
      event.Mods |= GLFW_MOD_CONTROL;
    }
  }
#endif

  if (overlays.Palette() &&
      (overlays.IsOpen(OverlayId::Palette) || !pressed) &&
      event.Button == GuiMouseButton::Left)
  {
    overlays.Palette()->SetPointerPressed(pressed);
  }
  auto *session = app.GetGameSessionPtr();
  if (app.GetState() == AppState::InGame && pressed &&
      event.Button == GuiMouseButton::Middle && !overlays.IsAnyOpen() &&
      session)
  {
    return session->PickBlockUnderCrosshair();
  }
  if (app.GetState() == AppState::InGame)
  {
    app.GetDragController().SetCursorPosition(x, y);
    if (overlays.CharacterSheet())
    {
      overlays.CharacterSheet()->SetPointerPosition(x, y);
    }
    const bool sheetRight = overlays.IsOpen(OverlayId::CharacterSheet) &&
                            event.Button == GuiMouseButton::Right;
    if ((event.Button == GuiMouseButton::Left || sheetRight) && !pressed)
    {
      if ((session && session->IsDragging()) || overlays.GetPressedWidget() ||
          overlays.HasAnyCapture())
      {
        app.FinishInventoryPointerGesture(event);
        return true;
      }
    }
    if ((overlays.Popup() && overlays.Popup()->IsOpen()) ||
        overlays.IsOpen(OverlayId::Console))
    {
      if (overlays.Console() &&
          overlays.Console()->RouteMouseButton(
              event, app.GetGuiPtr()->GetRenderer()))
      {
        return true;
      }
    }
    if (event.Button == GuiMouseButton::Left || sheetRight)
    {
      if (app.TryRouteInGameOverlay(event, pressed))
      {
        return true;
      }
      if (app.IsFreeCursor() && pressed)
      {
        app.RecaptureMouseForLook();
        return true;
      }
    }
    return false;
  }

  return pressed ? app.GetGuiPtr()->RouteMouseDown(event)
                 : app.GetGuiPtr()->RouteMouseUp(event);
}

bool UInputRouter::RouteMouseMove(IUApplicationState &app, int x, int y,
                                  int pointer_id)
{
  GuiMouseEvent event;
  event.X = x;
  event.Y = y;
  event.PointerId = pointer_id;
  auto &overlays = app.GetOverlays();
  if (overlays.IsOpen(OverlayId::ItemLab))
  {
    app.GetGuiPtr()->RouteMouseMove(event);
    return true;
  }
  if (app.GetState() == AppState::InGame && overlays.Hud())
  {
    overlays.Hud()->SetPointerPosition(x, y);
  }
  if (overlays.IsOpen(OverlayId::Palette) && overlays.Palette())
  {
    overlays.Palette()->SetPointerPosition(x, y);
  }
  if (overlays.IsOpen(OverlayId::WorldGen) && overlays.WorldGen())
  {
    overlays.WorldGen()->SetPointerPosition(x, y);
  }
  if (app.GetState() == AppState::InGame)
  {
    app.GetDragController().SetCursorPosition(x, y);
    if (overlays.CharacterSheet())
    {
      overlays.CharacterSheet()->SetPointerPosition(x, y);
    }
#if defined(__ANDROID__)
    if (auto *touch = overlays.GetHudTouch(overlays.NormalizePointer(pointer_id)))
    {
      touch->OnMouseMove(event);
      return true;
    }
#endif
    auto *session = app.GetGameSessionPtr();
    if (overlays.GetPressedWidget() && !(session && session->IsDragging()))
    {
      overlays.GetPressedWidget()->OnMouseMove(event);
      return true;
    }
    if (session && session->IsDragging())
    {
      return true;
    }
    if (overlays.RouteCapturedMove(event, pointer_id))
    {
      return true;
    }
    if (overlays.Popup() && overlays.Popup()->IsOpen() &&
        overlays.Popup()->OnMouseMove(event))
    {
      return true;
    }
    if (overlays.IsOpen(OverlayId::Console) && overlays.Console() &&
        overlays.Console()->RouteMouseMove(event,
                                           app.GetGuiPtr()->GetRenderer()))
    {
      return true;
    }
#if defined(__ANDROID__)
    if (overlays.Hud() && overlays.Hud()->RouteTouchMove(pointer_id, x, y))
    {
      return true;
    }
#endif
    return overlays.RouteHoverMove(event);
  }
  return app.GetGuiPtr()->RouteMouseMove(event);
}

bool UInputRouter::RouteScroll(IUApplicationState &app, double xoffset,
                               double yoffset, int mouse_x, int mouse_y)
{
  auto &overlays = app.GetOverlays();
  if (overlays.IsOpen(OverlayId::ItemLab))
  {
    app.GetGuiPtr()->RouteScroll(GuiScrollEvent{xoffset, yoffset}, mouse_x,
                                 mouse_y);
    return true;
  }
  if (app.GetState() == AppState::InGame)
  {
    if (overlays.RouteScroll(GuiScrollEvent{xoffset, yoffset}, mouse_x,
                             mouse_y))
    {
      return true;
    }
    auto *session = app.GetGameSessionPtr();
    auto *world = app.GetWorldPtr();
    if (session && world)
    {
      if (auto camera = world->GetCurrentUserCamera())
      {
        if (!camera->IsIsometricProjection() && yoffset != 0.0)
        {
          constexpr size_t kSlots = 10;
          const size_t row = session->GetActiveHotbarRow();
          const size_t current = session->GetSelectedSlot(row);
          const int delta = yoffset > 0.0 ? -1 : 1;
          const size_t next = static_cast<size_t>(
              (static_cast<int>(current) + delta + static_cast<int>(kSlots)) %
              static_cast<int>(kSlots));
          session->SelectSlot(row, next);
          return true;
        }
      }
    }
    return false;
  }
  return app.GetGuiPtr()->RouteScroll(GuiScrollEvent{xoffset, yoffset}, mouse_x,
                                      mouse_y);
}

} // namespace cutum
