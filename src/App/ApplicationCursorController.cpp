#include "App/ApplicationCursorController.h"

#include "App/Core.h"
#include "Render/Camera/Camera.h"
#include "World/Core/World.h"
#include "World/View/WorldViewSettings.h"
#ifdef __ANDROID__
#include "App/Platform/TouchInputBridge.h"
#else
#include "App/Platform/WindowManager.h"
#include <GLFW/glfw3.h>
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

} // namespace

AppCursorPolicy UApplicationCursorController::GetPolicy(
    AppState state, bool usesUiPointer, const UWorld *world,
    const UiSettings &ui) const
{
  if (usesUiPointer)
  {
    return AppCursorPolicy::Free;
  }
  if (state == AppState::InGame)
  {
    if (world)
    {
      if (world->GetViewSettings().Projection ==
          WorldProjectionMode::OrthographicIsometric)
      {
        return AppCursorPolicy::ConfinedVisible;
      }
      if (auto cam = world->GetCurrentUserCamera())
      {
        if (cam->IsIsometricProjection())
        {
          return AppCursorPolicy::ConfinedVisible;
        }
      }
    }
    if (ui.ControlScheme == ControlScheme::Classic)
    {
      return AppCursorPolicy::CapturedHidden;
    }
    return AppCursorPolicy::ConfinedVisible;
  }
  return AppCursorPolicy::Free;
}

void UApplicationCursorController::SyncGameplayLookCapture(
    GLFWwindow *window, UTouchInputBridge *touchBridge, UWorld *world)
{
  if (!world)
  {
    return;
  }
#ifndef __ANDROID__
  (void)touchBridge;
  if (window)
  {
    if (auto *wm = GetWindowManager(window))
    {
      wm->ResetGameplayMouseCapture();
      return;
    }
    double x = 0.0;
    double y = 0.0;
    glfwGetCursorPos(window, &x, &y);
    double fbX = x;
    double fbY = y;
    CursorWindowToFramebuffer(window, x, y, fbX, fbY);
    if (auto camera = world->GetCurrentUserCamera())
    {
      camera->ResetMouseMove(fbX, fbY);
    }
  }
#else
  (void)window;
  if (touchBridge)
  {
    touchBridge->ConsumeMouseDelta();
    const glm::vec2 pos = touchBridge->GetMousePosition();
    if (auto camera = world->GetCurrentUserCamera())
    {
      camera->ResetMouseMove(static_cast<double>(pos.x),
                             static_cast<double>(pos.y));
    }
  }
#endif
}

void UApplicationCursorController::SyncCursorVisibility(
    GLFWwindow *window, UTouchInputBridge *touchBridge, UWorld *world,
    AppState state, bool usesUiPointer, const UiSettings &ui)
{
  const AppCursorPolicy policy = GetPolicy(state, usesUiPointer, world, ui);
  const bool policyChanged = policy != LastPolicy;
  const bool leavingUiPointer = LastPolicy == AppCursorPolicy::Free &&
                                policy != AppCursorPolicy::Free &&
                                state == AppState::InGame;
  const bool captureModeChanged =
      policyChanged && state == AppState::InGame &&
      (LastPolicy == AppCursorPolicy::CapturedHidden ||
       policy == AppCursorPolicy::CapturedHidden);

#ifndef __ANDROID__
  if (window)
  {
    ApplyCursorPolicy(window, policy);
  }
#endif

  if (leavingUiPointer || captureModeChanged)
  {
    SyncGameplayLookCapture(window, touchBridge, world);
  }

  LastPolicy = policy;
}

void UApplicationCursorController::OnGameplayViewProjectionChanged(
    GLFWwindow *window, UTouchInputBridge *touchBridge,
    const std::shared_ptr<UWorld> &world, AppState state, bool usesUiPointer,
    const UiSettings &ui)
{
  if (!world)
  {
    return;
  }

#ifndef __ANDROID__
  if (window)
  {
    if (auto *wm = GetWindowManager(window))
    {
      wm->CancelGameplayPointerInteraction();
    }
  }
#endif

  LastPolicy = AppCursorPolicy::CapturedHidden;

  const bool iso = world->GetViewSettings().Projection ==
                       WorldProjectionMode::OrthographicIsometric ||
                   (world->GetCurrentUserCamera() &&
                    world->GetCurrentUserCamera()->IsIsometricProjection());

#ifndef __ANDROID__
  if (window && iso && state == AppState::InGame && !usesUiPointer)
  {
    CenterWindowCursor(window);
  }
#endif

  SyncCursorVisibility(window, touchBridge, world.get(), state, usesUiPointer,
                       ui);
  if (state == AppState::InGame && !usesUiPointer)
  {
    SyncGameplayLookCapture(window, touchBridge, world.get());
  }

  auto camera = world->GetCurrentUserCamera();
  if (!camera)
  {
    return;
  }

  if (iso)
  {
#ifndef __ANDROID__
    if (window)
    {
      double x = 0.0;
      double y = 0.0;
      glfwGetCursorPos(window, &x, &y);
      double fbX = x;
      double fbY = y;
      CursorWindowToFramebuffer(window, x, y, fbX, fbY);
      camera->UpdatePointerAim(world, fbX, fbY);
    }
#else
    if (touchBridge)
    {
      const glm::vec2 pos = touchBridge->GetMousePosition();
      camera->UpdatePointerAim(world, pos.x, pos.y);
    }
#endif
  }
  else
  {
    glm::vec3 origin;
    glm::vec3 dir;
    if (camera->TryGetCenterViewRay(origin, dir))
    {
      world->UpdateIntersection(origin, dir);
    }
  }
}

void UApplicationCursorController::HandleWindowFocus(
    GLFWwindow *window, UTouchInputBridge *touchBridge, UCore *core,
    UWorld *world, AppState state, bool usesUiPointer, const UiSettings &ui,
    bool focused)
{
  if (core)
  {
    core->SetAudioFocusMuted(!focused);
  }
#ifndef __ANDROID__
  if (!window)
  {
    return;
  }
  if (!focused)
  {
    ReleasePlatformCursorClip();
    return;
  }
  SyncCursorVisibility(window, touchBridge, world, state, usesUiPointer, ui);
#else
  (void)window;
  (void)touchBridge;
  (void)world;
  (void)state;
  (void)usesUiPointer;
  (void)ui;
  (void)focused;
#endif
}

void UApplicationCursorController::ClearGameplayKeyboard(
    UWorld *world, UTouchInputBridge *touchBridge) const
{
  if (!world)
  {
    return;
  }
  if (auto camera = world->GetCurrentUserCamera())
  {
    camera->ResetAllKeyStatus();
  }
#if defined(__ANDROID__)
  if (touchBridge)
  {
    touchBridge->ResetSprint();
  }
#else
  (void)touchBridge;
#endif
}

} // namespace cutum
