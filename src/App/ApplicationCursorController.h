#ifndef APPLICATION_CURSOR_CONTROLLER_H
#define APPLICATION_CURSOR_CONTROLLER_H

#include "App/Platform/CursorCapture.h"
#include "App/Settings/AppState.h"
#include "App/Settings/UiSettings.h"
#include <memory>

struct GLFWwindow;

namespace cutum
{

class UWorld;
class UCore;
class UTouchInputBridge;

/// Cursor capture policy, focus muting, and projection-switch pointer sync
/// (extracted from UApplication).
class UApplicationCursorController
{
public:
  AppCursorPolicy GetPolicy(AppState state, bool usesUiPointer,
                            const UWorld *world, const UiSettings &ui) const;

  void SyncCursorVisibility(GLFWwindow *window, UTouchInputBridge *touchBridge,
                            UWorld *world, AppState state, bool usesUiPointer,
                            const UiSettings &ui);

  void SyncGameplayLookCapture(GLFWwindow *window,
                               UTouchInputBridge *touchBridge, UWorld *world);

  void OnGameplayViewProjectionChanged(GLFWwindow *window,
                                       UTouchInputBridge *touchBridge,
                                       const std::shared_ptr<UWorld> &world,
                                       AppState state, bool usesUiPointer,
                                       const UiSettings &ui);

  void HandleWindowFocus(GLFWwindow *window, UTouchInputBridge *touchBridge,
                         UCore *core, UWorld *world, AppState state,
                         bool usesUiPointer, const UiSettings &ui,
                         bool focused);

  void ClearGameplayKeyboard(UWorld *world,
                             UTouchInputBridge *touchBridge) const;

  AppCursorPolicy GetLastPolicy() const noexcept { return LastPolicy; }

private:
  AppCursorPolicy LastPolicy{AppCursorPolicy::Free};
};

} // namespace cutum

#endif // APPLICATION_CURSOR_CONTROLLER_H
