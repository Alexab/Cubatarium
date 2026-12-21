#include "App/StoredApplicationActions.h"
#include "App/Input/InputRouter.h"
#include "App/Input/PlayerBindings.h"

#include "App/Application.h"
#include "App/Settings/AppState.h"
#include "Creatures/Core/Creature.h"
#include "Game/GameSession.h"
#include "Game/Inventory/HotbarInput.h"
#include "Game/Inventory/SlotInteraction.h"
#include "Game/ModePolicy.h"
#include "Game/WorldGameMode.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Screens/ConsoleScreen.h"
#include "Gui/Screens/MainMenuScreen.h"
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
#include "App/Platform/GlfwKeyCompat.h"
#endif
#include <cctype>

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

bool KeyNameIs(const std::string &Name, int glfwKey)
{
  return glfwKey >= 0 && PlayerBindings::KeyCode(Name) == glfwKey;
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

bool UInputRouter::RouteItemAction(UApplication &app, PlayerItemAction action)
{
  if (app.State != AppState::InGame || !app.World)
    return false;
  auto *actor = app.World->GetControlledCreature();
  if (!actor)
    return false;
  auto &physics = UWorldItemSystem::Instance();
  const bool blocked = app.PauseOpen || app.DeathScreenOpen || app.ItemLabOpen ||
                       app.ConsoleOpen || app.PaletteOpen || app.CharacterSheetOpen ||
                       app.CraftingOpen || app.AnvilOpen || app.WorldGenOpen ||
                       app.World->IsPlayerDead() ||
                       (app.GameSession && app.GameSession->IsDragging());
  if (action == PlayerItemAction::CancelThrow ||
      action == PlayerItemAction::ReleaseThrow)
  {
    if (actor->ThrowCharge <= 0)
      return false;
    PlayerAimRay aim;
    if (action == PlayerItemAction::ReleaseThrow && !blocked &&
        app.World->GetPlayerAimRay(aim))
      physics.Release(*app.World, *actor, app.World->GetPlayerAimDirectionFromEye(aim));
    else
      physics.CancelCharge(*actor);
    return true;
  }
  if (blocked)
    return false;
  if (action == PlayerItemAction::DropOne)
  {
    if (!app.GameSession)
      return false;
    app.GameSession->DiscardInventory();
    return true;
  }
  PlayerAimRay aim;
  if (!app.World->GetPlayerAimRay(aim))
    return false;
  std::string reason;
  const bool ok = action == PlayerItemAction::Grab
                      ? physics.Grab(*app.World, *actor, aim, reason)
                      : physics.BeginThrow(*app.World, *actor, reason);
  if (!ok && app.Geometry)
    app.Geometry->ShowTransientMessage(reason, 2.f);
  return true;
}

bool UInputRouter::RoutePhysicalActions(UApplication &app, int key, int action)
{
  if (key == GLFW_KEY_ESCAPE && action == GLFW_PRESS)
    return RouteItemAction(app, PlayerItemAction::CancelThrow);
  if (KeyNameIs(app.Ui.ThrowKey, key) && action != GLFW_REPEAT)
    return RouteItemAction(app, action == GLFW_PRESS ? PlayerItemAction::BeginThrow
                                                       : PlayerItemAction::ReleaseThrow);
  if (action == GLFW_PRESS && KeyNameIs(app.Ui.GrabKey, key))
    return RouteItemAction(app, PlayerItemAction::Grab);
  return false;
}

void UInputRouter::ToggleInventory(UApplication &app)
{
  if (app.State != AppState::InGame || app.ConsoleOpen || app.PauseOpen ||
      app.DeathScreenOpen || app.ItemLabOpen)
    return;
  if (app.CharacterSheetOpen || app.PaletteOpen)
  {
    app.CharacterSheetOpen = false;
    app.PaletteOpen = false;
    if (app.CharacterSheetScreen)
      app.CharacterSheetScreen->SetVisible(false);
    if (app.PaletteScreen)
      app.PaletteScreen->SetVisible(false);
    app.SyncCursorVisibility();
  }
  else if (app.GameSession && app.World)
  {
    RouteItemAction(app, PlayerItemAction::CancelThrow);
    app.GameSession->OpenPlayerWindow(
        app.World->GetGameMode() == WorldGameMode::Creative ? 4 : 0);
  }
  app.GuiContext->ClearInputState();
}

bool UInputRouter::RouteKey(UApplication &app, int key, int action, int mods)
{

  GuiKeyEvent event = MakeGuiKeyEvent(key, action, mods);
  // The pause menu is modal: only Esc (resume) reaches the game.
  if (app.State == AppState::InGame && app.PauseOpen)
  {
    if (action == GLFW_PRESS && key == GLFW_KEY_ESCAPE)
      app.ResumeFromPause();
    return true;
  }
  if (app.State == AppState::InGame && action == GLFW_PRESS &&
      key == GLFW_KEY_F8 && (mods & GLFW_MOD_CONTROL) != 0)
  {
    if (app.ItemLabOpen || (app.World && ModePolicy::AllowsWorldDebugKeys(
                               app.World->GetGameMode(), app.Ui.DebugTools)))
      app.ToggleItemLab();
    return true;
  }
  if (app.ItemLabOpen)
  {
    if (action == GLFW_PRESS && key == GLFW_KEY_ESCAPE)
      app.ToggleItemLab();
    else
      app.GuiContext->RouteKey(event);
    return true;
  }
  if (key != GLFW_KEY_ESCAPE && app.CharacterSheetOpen &&
      app.CharacterSheetScreen && app.CharacterSheetScreen->IsSearchFocused())
  {
    app.CharacterSheetScreen->RouteTextKey(event);
    return true;
  }
  if (key != GLFW_KEY_ESCAPE && app.CraftingOpen && app.CraftingScreen &&
      app.CraftingScreen->IsSearchFocused())
  {
    app.CraftingScreen->RouteTextKey(event);
    return true;
  }

  if (app.World && app.World->IsHardcoreDead() && !app.DeathScreenOpen)
  {
    if (action == GLFW_PRESS && key == GLFW_KEY_ESCAPE)
    {
      app.SaveIfNeededAndProceed(ApplicationReturnMenuAction{&app});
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
    return true;

  if (action == GLFW_PRESS && app.State == AppState::InGame)
  {
    if (key == GLFW_KEY_ESCAPE)
    {
      if (app.ConsoleOpen && app.ConsoleScreen &&
          app.ConsoleScreen->IsPopupOpen())
      {
        if (app.OverlayPopup)
        {
          app.OverlayPopup->Close();
        }
        return true;
      }
      if (app.ConsoleOpen)
      {
        app.ScreenNav.CloseConsoleOverlay();
        return true;
      }
      if (app.PaletteOpen)
      {
        app.ScreenNav.CloseInventoryPalette();
        return true;
      }
      if (app.WorldGenOpen)
      {
        app.ScreenNav.CloseWorldGenOverlay();
        return true;
      }
      if (app.CharacterSheetOpen)
      {
        app.CharacterSheetOpen = false;
        if (app.CharacterSheetScreen)
        {
          app.CharacterSheetScreen->SetVisible(false);
        }
        app.GuiContext->ClearInputState();
        app.SyncCursorVisibility();
        return true;
      }
      if (app.CraftingOpen)
      {
        app.CloseCraftingScreen();
        app.GuiContext->ClearInputState();
        app.SyncCursorVisibility();
        return true;
      }
      if (app.AnvilOpen)
      {
        app.CloseAnvilScreen();
        app.GuiContext->ClearInputState();
        app.SyncCursorVisibility();
        return true;
      }
      // Esc opens the pause menu (Resume / Settings / Save and Quit) instead
      // of dropping straight to the main menu.
      app.OpenPauseMenu();
      return true;
    }
    if (!app.ConsoleOpen && key == GLFW_KEY_LEFT_ALT)
    {
#ifndef __ANDROID__
      app.FreeCursor = !app.FreeCursor;
      if (app.FreeCursor)
      {
        if (app.Geometry)
          app.Geometry->ShowTransientMessage(
              app.GetGui().Tr("Free cursor | Alt to resume mouse look"), 2.5f);
        if (auto *wm = GetWindowManager(app.Window))
        {
          wm->ResetGameplayMouseCapture();
        }
        if (app.World && app.Window)
        {
          double x = 0.0;
          double y = 0.0;
          glfwGetCursorPos(app.Window, &x, &y);
          double fb_x = x;
          double fb_y = y;
          CursorWindowToFramebuffer(app.Window, x, y, fb_x, fb_y);
          if (auto camera = app.World->GetCurrentUserCamera())
          {
            camera->ResetMouseMove(fb_x, fb_y);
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
    if (KeyNameIs(app.Ui.ConsoleKey, key))
    {
      app.ConsoleOpen = !app.ConsoleOpen;
#if defined(__ANDROID__)
      if (app.ConsoleOpen && app.HudScreen)
      {
        app.HudScreen->ReleaseTouchCaptures();
      }
#endif
      if (app.ConsoleScreen)
      {
        app.ConsoleScreen->SetVisible(app.ConsoleOpen);
      }
      if (app.ConsoleOpen)
      {
        app.ClearGameplayKeyboard();
        app.SuppressConsoleToggleChar = true;
      }
      else
      {
        app.SuppressConsoleToggleChar = false;
        app.GuiContext->ClearInputState();
      }
      app.SyncCursorVisibility();
      return true;
    }
    if (!app.ConsoleOpen && key == GLFW_KEY_F5 && app.World)
    {
      if (auto cam = app.World->GetCurrentUserCamera())
      {
        cam->CyclePerspective();
        if (app.Geometry)
        {
          app.Geometry->ShowTransientMessage(
              cam->GetViewController().ViewLabel(*cam), 1.5);
        }
      }
      return true;
    }
    if (!app.ConsoleOpen && app.World &&
        (key == GLFW_KEY_Q || key == GLFW_KEY_E))
    {
      if (auto cam = app.World->GetCurrentUserCamera())
      {
        bool assigned = false;
        for (const auto &binding : PlayerBindings::Bindings)
          if (binding.key != &UiSettings::DropKey &&
              KeyNameIs(app.Ui.*binding.key, key))
            assigned = true;
        if (cam->IsIsometricProjection() && !assigned)
        {
          cam->SnapIsoCameraYaw(key == GLFW_KEY_Q ? -1 : 1);
          return true;
        }
      }
    }
    if (KeyNameIs(app.Ui.DropKey, key) &&
        RouteItemAction(app, PlayerItemAction::DropOne))
      return true;
    if (!app.ConsoleOpen && KeyNameIs(app.Ui.PaletteKey, key))
    {
      if (app.GameSession && app.World &&
          ModePolicy::AllowsCreativePalette(app.World->GetGameMode()))
        app.GameSession->OpenPlayerWindow(4);
      else if (app.Geometry)
        app.Geometry->ShowTransientMessage("Catalog is available in Creative",
                                           2.f);
      return true;
    }
    if (!app.ConsoleOpen && KeyNameIs(app.Ui.CraftKey, key))
    {
      app.OpenCraftingScreen();
      return true;
    }
    if (!app.ConsoleOpen && KeyNameIs(app.Ui.InventoryKey, key))
    {
      ToggleInventory(app);
      return true;
    }

    if (!app.ConsoleOpen && KeyNameIs(app.Ui.WorldGenKey, key) &&
        !app.WorldGenOpen && app.World &&
        !ModePolicy::AllowsWorldDebugKeys(app.World->GetGameMode(),
                                          app.Ui.DebugTools))
    {
      if (app.Geometry)
        app.Geometry->ShowTransientMessage("World generation is Creative-only",
                                           2.f);
      return true;
    }
    if (!app.ConsoleOpen && KeyNameIs(app.Ui.WorldGenKey, key))
    {
      if (app.WorldGenOpen)
      {
        app.CloseWorldGenScreen();
        app.GuiContext->ClearInputState();
      }
      else if (app.WorldGenScreen)
      {
        app.WorldGenOpen = true;
        app.PaletteOpen = false;
        app.CharacterSheetOpen = false;
        if (app.PaletteScreen)
        {
          app.PaletteScreen->SetVisible(false);
        }
        if (app.CharacterSheetScreen)
        {
          app.CharacterSheetScreen->SetVisible(false);
        }
        app.WorldGenScreen->SetVisible(true);
      }
      app.SyncCursorVisibility();
      return true;
    }
    if (!app.ConsoleOpen && KeyNameIs(app.Ui.CharacterKey, key))
    {
      app.CharacterSheetOpen = !app.CharacterSheetOpen;
      if (app.CharacterSheetOpen)
      {
        app.PaletteOpen = false;
        app.CloseWorldGenScreen();
        if (app.PaletteScreen)
        {
          app.PaletteScreen->SetVisible(false);
        }
      }
      else
      {
        app.GuiContext->ClearInputState();
      }
      if (app.CharacterSheetScreen)
      {
        app.CharacterSheetScreen->SetVisible(app.CharacterSheetOpen);
        if (app.CharacterSheetOpen)
          app.CharacterSheetScreen->SetSection(1);
      }
      app.SyncCursorVisibility();
      return true;
    }
    if (app.ConsoleOpen && key == GLFW_KEY_ENTER && app.ConsoleScreen)
    {
      app.ConsoleScreen->SubmitCommand();
      return true;
    }
    if (!app.ConsoleOpen)
    {
      const int hotbarSlot = PrimaryHotbarIndexFromGlfwKey(key);
      if (hotbarSlot >= 0 && app.GameSession)
      {
        if ((mods & GLFW_MOD_ALT) != 0)
        {
          return true;
        }
        if (app.CharacterSheetOpen && app.CharacterSheetScreen)
        {
          if (app.CharacterSheetScreen->IsEditingText())
            return app.GuiContext->RouteKey(event);
          size_t source = 0;
          if (app.CharacterSheetScreen->PickBackpackSlot(
                  app.DragCursorX, app.DragCursorY, source))
          {
            const auto entry =
                app.GameSession->GetHotbarEntryRef(source / 10, source % 10);
            SlotAddress from;
            from.surface = SlotSurface::Hotbar;
            from.bar = source / 10;
            from.slot = source % 10;
            SlotAddress to;
            to.surface = SlotSurface::Hotbar;
            to.bar = app.GameSession->GetActiveHotbarRow();
            to.slot = static_cast<size_t>(hotbarSlot);
            app.GameSession->BeginDragFromSlot(from, entry);
            app.GameSession->DropOnSlot(to);
            return true;
          }
        }
        app.GameSession->OnPrimaryHotbarKey(hotbarSlot);
        return true;
      }
    }
  }

  if (action == GLFW_PRESS && app.State == AppState::MainMenu &&
      key == GLFW_KEY_ESCAPE)
  {
    if (app.ProgressScreen)
    {
      app.ScheduleDeferredMenuAction(ApplicationShowMenuAction{&app});
      return true;
    }
    if (app.MainMenuScreen && app.MainMenuScreen->IsQuitConfirmationVisible())
    {
      app.MainMenuScreen->ShowQuitConfirmation(false);
      return true;
    }
    if (app.MenuSubview != MenuSubview::Main)
    {
      app.ScreenNav.ShowMainMenu();
      return true;
    }
    if (app.HasWorldSession())
    {
      app.RequestEnterGame();
      return true;
    }
    if (app.MainMenuScreen)
    {
      app.MainMenuScreen->ShowQuitConfirmation(true);
      return true;
    }
  }

  if (app.State == AppState::InGame && app.ConsoleOpen && app.ConsoleScreen)
  {
    if (KeyNameIs(app.Ui.ConsoleKey, key))
    {
      return true;
    }
    app.ConsoleScreen->RouteKey(event);
    return true;
  }

  if (app.GuiContext->RouteKey(event))
  {
    return true;
  }
  return false;
}

bool UInputRouter::RouteChar(UApplication &app, unsigned int codepoint)
{
  if (app.ItemLabOpen)
  {
    app.GuiContext->RouteChar(GuiCharEvent{codepoint});
    return true;
  }

  if (app.State == AppState::InGame && app.ConsoleOpen && app.ConsoleScreen)
  {
    if (app.SuppressConsoleToggleChar)
    {
      app.SuppressConsoleToggleChar = false;
      return true;
    }
    app.ConsoleScreen->RouteChar(GuiCharEvent{codepoint});
    return true;
  }
  if (app.CharacterSheetOpen && app.CharacterSheetScreen &&
      app.CharacterSheetScreen->IsSearchFocused())
    return app.CharacterSheetScreen->RouteTextChar(GuiCharEvent{codepoint});
  if (app.CraftingOpen && app.CraftingScreen &&
      app.CraftingScreen->IsSearchFocused())
    return app.CraftingScreen->RouteTextChar(GuiCharEvent{codepoint});
  app.SuppressConsoleToggleChar = false;
  return app.GuiContext->RouteChar(GuiCharEvent{codepoint});
}

bool UInputRouter::RouteMouseButton(UApplication &app, int button, bool pressed,
                                    int x, int y, int pointer_id)
{

  GuiMouseEvent event;
  event.X = x;
  event.Y = y;
  event.PointerId = pointer_id;
  event.Button = button == GLFW_MOUSE_BUTTON_RIGHT    ? GuiMouseButton::Right
                 : button == GLFW_MOUSE_BUTTON_MIDDLE ? GuiMouseButton::Middle
                                                      : GuiMouseButton::Left;
  event.Pressed = pressed;
  if (app.ItemLabOpen)
  {
    if (pressed)
      app.GuiContext->RouteMouseDown(event);
    else
      app.GuiContext->RouteMouseUp(event);
    return true;
  }
#ifndef __ANDROID__
  if (app.Window &&
      (glfwGetKey(app.Window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
       glfwGetKey(app.Window, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS))
    event.Mods |= GLFW_MOD_SHIFT;
  if (app.Window &&
      (glfwGetKey(app.Window, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS ||
       glfwGetKey(app.Window, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS))
    event.Mods |= GLFW_MOD_CONTROL;
#endif

  if (app.IsPaused() && event.Button != GuiMouseButton::Left)
    return true;
  if (app.PaletteScreen && (app.PaletteOpen || !pressed) &&
      event.Button == GuiMouseButton::Left)
  {
    app.PaletteScreen->SetPointerPressed(pressed);
  }
  if (app.State == AppState::InGame && pressed &&
      event.Button == GuiMouseButton::Middle && !app.ConsoleOpen &&
      !app.PaletteOpen && !app.CharacterSheetOpen && !app.CraftingOpen &&
      !app.AnvilOpen && !app.WorldGenOpen && app.GameSession)
    return app.GameSession->PickBlockUnderCrosshair();
  if (app.State == AppState::InGame)
  {
    app.DragCursorX = x;
    app.DragCursorY = y;
    if (app.CharacterSheetScreen)
      app.CharacterSheetScreen->SetPointerPosition(x, y);
    if ((event.Button == GuiMouseButton::Left ||
         (app.CharacterSheetOpen && event.Button == GuiMouseButton::Right)) &&
        !pressed)
    {
      if ((app.GameSession && app.GameSession->IsDragging()) ||
          app.OverlayPressedWidget || app.HasAnyOverlayCapture())
      {
        app.FinishInventoryPointerGesture(event);
        return true;
      }
    }
    if ((app.OverlayPopup && app.OverlayPopup->IsOpen()) || app.ConsoleOpen)
    {
      if (app.ConsoleScreen && app.ConsoleScreen->RouteMouseButton(
                                   event, app.GuiContext->GetRenderer()))
      {
        return true;
      }
    }
    if (event.Button == GuiMouseButton::Left ||
        (app.CharacterSheetOpen && event.Button == GuiMouseButton::Right))
    {
      if (app.TryRouteInGameOverlay(event, pressed))
      {
        return true;
      }
      if (app.FreeCursor && pressed)
      {
        app.RecaptureMouseForLook();
        return true;
      }
    }
    return false;
  }

  return pressed ? app.GuiContext->RouteMouseDown(event)
                 : app.GuiContext->RouteMouseUp(event);
}

bool UInputRouter::RouteMouseMove(UApplication &app, int x, int y,
                                  int pointer_id)
{

  GuiMouseEvent event;
  event.X = x;
  event.Y = y;
  event.PointerId = pointer_id;
  if (app.ItemLabOpen)
  {
    app.GuiContext->RouteMouseMove(event);
    return true;
  }
  if (app.IsPaused())
  {
    if (app.PauseScreen && app.PauseScreen->GetRoot())
      app.PauseScreen->GetRoot()->OnMouseMove(event);
    return true;
  }
  if (app.State == AppState::InGame && app.HudScreen)
  {
    app.HudScreen->SetPointerPosition(x, y);
  }
  if (app.PaletteOpen && app.PaletteScreen)
  {
    app.PaletteScreen->SetPointerPosition(x, y);
  }
  if (app.WorldGenOpen && app.WorldGenScreen)
  {
    app.WorldGenScreen->SetPointerPosition(x, y);
  }
  if (app.State == AppState::InGame)
  {
    app.DragCursorX = x;
    app.DragCursorY = y;
    if (app.CharacterSheetScreen)
      app.CharacterSheetScreen->SetPointerPosition(x, y);
#if defined(__ANDROID__)
    if (auto *touch = app.HudTouches[app.NormalizeOverlayPointer(pointer_id)])
    {
      touch->OnMouseMove(event);
      return true;
    }
#endif
    // Deliver move to the pressed overlay leaf so GuiSlot can BeginDrag.
    if (app.OverlayPressedWidget &&
        !(app.GameSession && app.GameSession->IsDragging()))
    {
      app.OverlayPressedWidget->OnMouseMove(event);
      return true;
    }
    if (app.GameSession && app.GameSession->IsDragging())
    {
      return true;
    }
    const int pointerIndex = app.NormalizeOverlayPointer(pointer_id);
    const UApplication::OverlayPointerCapture capture =
        app.OverlayCaptures[pointerIndex];
    if (capture != UApplication::OverlayPointerCapture::None)
    {
      auto routeCapturedMove = [&](UGuiWidget *root) -> bool
      { return root && root->OnMouseMove(event); };
      switch (capture)
      {
      case UApplication::OverlayPointerCapture::Palette:
        if (app.PaletteOpen && routeCapturedMove(app.GetPlayerWindowRoot()))
        {
          return true;
        }
        break;
      case UApplication::OverlayPointerCapture::Console:
        if (app.ConsoleOpen && routeCapturedMove(app.ConsoleScreen->GetRoot()))
        {
          return true;
        }
        break;
      case UApplication::OverlayPointerCapture::WorldGen:
        if (app.WorldGenOpen &&
            routeCapturedMove(app.WorldGenScreen->GetRoot()))
        {
          return true;
        }
        break;
      case UApplication::OverlayPointerCapture::Hud:
        if (routeCapturedMove(app.HudScreen ? app.HudScreen->GetRoot()
                                            : nullptr))
        {
          return true;
        }
        break;
      case UApplication::OverlayPointerCapture::CharacterSheet:
        if (app.CharacterSheetOpen && app.CharacterSheetScreen &&
            routeCapturedMove(app.GetPlayerWindowRoot()))
        {
          return true;
        }
        break;
      case UApplication::OverlayPointerCapture::Crafting:
        if (app.CraftingOpen && app.CraftingScreen &&
            routeCapturedMove(app.CraftingScreen->GetRoot()))
        {
          return true;
        }
        break;
      case UApplication::OverlayPointerCapture::Anvil:
        if (app.AnvilOpen && app.AnvilScreen &&
            routeCapturedMove(app.AnvilScreen->GetRoot()))
        {
          return true;
        }
        break;
      default:
        break;
      }
    }
    if (app.OverlayPopup && app.OverlayPopup->IsOpen())
    {
      if (app.OverlayPopup->OnMouseMove(event))
      {
        return true;
      }
    }
    if (app.ConsoleOpen && app.ConsoleScreen &&
        app.ConsoleScreen->RouteMouseMove(event, app.GuiContext->GetRenderer()))
    {
      return true;
    }
#if defined(__ANDROID__)
    if (app.HudScreen && app.HudScreen->RouteTouchMove(pointer_id, x, y))
    {
      return true;
    }
#endif
    auto routeMove = [&](UGuiWidget *root) -> bool
    { return root && root->OnMouseMove(event); };
    bool handled = false;
    if (app.PaletteOpen)
    {
      handled |= routeMove(app.GetPlayerWindowRoot());
    }
    if (app.WorldGenOpen)
    {
      handled |= routeMove(app.WorldGenScreen->GetRoot());
    }
    if (app.CharacterSheetOpen && app.CharacterSheetScreen)
    {
      handled |= routeMove(app.GetPlayerWindowRoot());
    }
    if (app.CraftingOpen && app.CraftingScreen)
    {
      handled |= routeMove(app.CraftingScreen->GetRoot());
    }
    if (app.AnvilOpen && app.AnvilScreen)
    {
      handled |= routeMove(app.AnvilScreen->GetRoot());
    }
    handled |= routeMove(app.HudScreen ? app.HudScreen->GetRoot() : nullptr);
    return handled;
  }
  return app.GuiContext->RouteMouseMove(event);
}

bool UInputRouter::RouteScroll(UApplication &app, double xoffset,
                               double yoffset, int mouse_x, int mouse_y)
{
  if (app.IsPaused())
    return true;
  if (app.ItemLabOpen)
  {
    app.GuiContext->RouteScroll(GuiScrollEvent{xoffset, yoffset}, mouse_x,
                                mouse_y);
    return true;
  }

  if (app.State == AppState::InGame)
  {
    GuiScrollEvent event{xoffset, yoffset};
    auto routeScroll = [&](UGuiWidget *root) -> bool
    { return root && root->ScrollAtPoint(mouse_x, mouse_y, event); };
    if (app.CharacterSheetOpen)
    {
      routeScroll(app.CharacterSheetScreen ? app.GetPlayerWindowRoot()
                                           : nullptr);
      return true;
    }
    if (app.CraftingOpen)
    {
      routeScroll(app.CraftingScreen ? app.CraftingScreen->GetRoot() : nullptr);
      return true;
    }
    if (app.AnvilOpen)
      return true;
    if (app.WorldGenOpen &&
        routeScroll(app.WorldGenScreen ? app.WorldGenScreen->GetRoot()
                                       : nullptr))
    {
      return true;
    }
    if (app.PaletteOpen &&
        routeScroll(app.PaletteScreen ? app.GetPlayerWindowRoot() : nullptr))
    {
      return true;
    }
    if (app.ConsoleOpen &&
        routeScroll(app.ConsoleScreen ? app.ConsoleScreen->GetRoot() : nullptr))
    {
      return true;
    }
    if (routeScroll(app.HudScreen ? app.HudScreen->GetRoot() : nullptr))
    {
      return true;
    }
    // Perspective: Minecraft-style hotbar cycle. Isometric keeps camera zoom.
    if (app.GameSession && app.World)
    {
      if (auto camera = app.World->GetCurrentUserCamera())
      {
        if (!camera->IsIsometricProjection() && yoffset != 0.0)
        {
          // Cycle the active row, like the number keys (it always cycled
          // row 0 and jumped away from a selected second row).
          constexpr size_t kSlots = 10;
          const size_t row = app.GameSession->GetActiveHotbarRow();
          const size_t current = app.GameSession->GetSelectedSlot(row);
          const int delta = yoffset > 0.0 ? -1 : 1;
          const size_t next = static_cast<size_t>(
              (static_cast<int>(current) + delta + static_cast<int>(kSlots)) %
              static_cast<int>(kSlots));
          app.GameSession->SelectSlot(row, next);
          return true;
        }
      }
    }
    return false;
  }
  return app.GuiContext->RouteScroll(GuiScrollEvent{xoffset, yoffset}, mouse_x,
                                     mouse_y);
}

} // namespace cutum
