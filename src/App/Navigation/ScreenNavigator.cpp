#include "App/Navigation/ScreenNavigator.h"

#include "App/IUApplicationState.h"
#include "App/OverlayManager.h"
#include "App/Platform/CursorCapture.h"
#include "App/Settings/AppState.h"
#include "Audio/AudioApi.h"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include "Game/GameSession.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Screens/LoadWorldScreen.h"
#include "Gui/Screens/MainMenuScreen.h"
#include "Gui/Screens/NewWorldScreen.h"
#include "Gui/Screens/SettingsScreen.h"
#include "Gui/Screens/WorldResourcePacksScreen.h"
#ifndef __ANDROID__
#include "App/Platform/WindowManager.h"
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

void PostUiOpenAudio()
{
  UAudioEvent audio;
  audio.Kind = AudioEventKind::UiOpen;
  UAudioApi::Post(audio);
}

} // namespace

UScreenNavigator::UScreenNavigator(IUApplicationState *application)
    : Application(application)
{
}

void UScreenNavigator::ShowMainMenu()
{
  if (!Application)
  {
    return;
  }
  Application->SetProgressScreen(nullptr);
  Application->GetOverlays().CloseWorldMenuOverlays();
  Application->SetFreeCursor(false);
  auto menu =
      std::make_unique<UMainMenuScreen>(Application->GetGameSessionPtr());
  auto *incoming = menu.get();
  Application->SetMainMenuScreen(nullptr);
  Application->SetMenuSubview(MenuSubview::Main);
  Application->GetGuiPtr()->SetScreen(std::move(menu));
  Application->SetMainMenuScreen(incoming);
  Application->SyncCursorVisibility();
}

void UScreenNavigator::ShowSettings()
{
  if (!Application)
  {
    return;
  }
  Application->GetOverlays().CloseWorldMenuOverlays();
  Application->SetFreeCursor(false);
  Application->SetMainMenuScreen(nullptr);
  Application->SetMenuSubview(MenuSubview::Settings);
  Application->GetGuiPtr()->SetScreen(
      std::make_unique<USettingsScreen>(Application->GetMenuHost()));
  Application->SyncCursorVisibility();
  PostUiOpenAudio();
}

void UScreenNavigator::ShowWorldSettings()
{
  if (!Application || !Application->HasWorldSession())
  {
    return;
  }
  Application->GetOverlays().CloseWorldMenuOverlays();
  Application->SetFreeCursor(false);
  Application->SetMainMenuScreen(nullptr);
  Application->SetMenuSubview(MenuSubview::WorldSettings);
  Application->GetGuiPtr()->SetScreen(
      std::make_unique<UWorldResourcePacksScreen>(
          Application->GetMenuHost(), [this]() { ShowMainMenu(); }));
  Application->SyncCursorVisibility();
  PostUiOpenAudio();
}

void UScreenNavigator::ShowNewWorld()
{
  if (!Application)
  {
    return;
  }
  Application->GetOverlays().CloseWorldMenuOverlays();
  Application->SetFreeCursor(false);
  Application->SetMainMenuScreen(nullptr);
  Application->SetMenuSubview(MenuSubview::NewWorld);
  Application->GetGuiPtr()->SetScreen(
      std::make_unique<UNewWorldScreen>(Application->GetMenuHost()));
  Application->SyncCursorVisibility();
  PostUiOpenAudio();
}

void UScreenNavigator::ShowLoadWorld()
{
  if (!Application)
  {
    return;
  }
  Application->GetOverlays().CloseWorldMenuOverlays();
  Application->SetFreeCursor(false);
  Application->SetMainMenuScreen(nullptr);
  Application->SetMenuSubview(MenuSubview::LoadWorld);
  Application->GetGuiPtr()->SetScreen(
      std::make_unique<ULoadWorldScreen>(Application->GetMenuHost()));
  Application->SyncCursorVisibility();
  PostUiOpenAudio();
}

void UScreenNavigator::ReturnToMainMenu()
{
  if (!Application)
  {
    return;
  }
  if (Application->GetState() == AppState::InGame)
  {
    if (auto *session = Application->GetGameSessionPtr())
    {
      session->SaveCommandHistory();
    }
#ifndef __ANDROID__
    if (auto *wm = GetWindowManager(Application->GetWindowPtr()))
    {
      wm->ResetGameplayMouseCapture();
    }
#endif
    Application->GetGuiPtr()->ClearInputState();
#ifndef __ANDROID__
    ReleasePlatformCursorClip();
#endif
#ifdef _WIN32
    HEAP_OPTIMIZE_RESOURCES_INFORMATION info{
        HEAP_OPTIMIZE_RESOURCES_CURRENT_VERSION, 0};
    HeapSetInformation(GetProcessHeap(), HeapOptimizeResources, &info,
                       sizeof(info));
#endif
  }
  Application->GetOverlays().CloseWorldMenuOverlays();
  Application->SetFreeCursor(false);
  Application->SetState(AppState::MainMenu);
  ShowMainMenu();
}

void UScreenNavigator::CloseInventoryPalette()
{
  if (!Application)
  {
    return;
  }
  Application->GetOverlays().CloseOverlay(OverlayId::Palette, true);
  Application->GetGuiPtr()->ClearInputState();
  Application->SyncCursorVisibility();
}

void UScreenNavigator::CloseConsoleOverlay()
{
  if (!Application)
  {
    return;
  }
  Application->GetOverlays().CloseOverlay(OverlayId::Console, true);
  Application->ClearGameplayKeyboard();
  Application->GetGuiPtr()->ClearInputState();
  Application->SyncCursorVisibility();
}

void UScreenNavigator::CloseWorldGenOverlay()
{
  if (!Application)
  {
    return;
  }
  Application->GetOverlays().CloseOverlay(OverlayId::WorldGen, true);
  Application->GetGuiPtr()->ClearInputState();
  Application->SyncCursorVisibility();
}

} // namespace cutum
