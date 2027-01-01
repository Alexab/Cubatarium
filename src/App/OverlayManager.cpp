#include "App/OverlayManager.h"

#include "App/Application.h"
#include "App/Input/InputRouter.h"
#include "App/Settings/UiSettings.h"
#include "Audio/AudioApi.h"
#include "Creatures/Core/Creature.h"
#include "Game/GameSession.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Screens/AnvilScreen.h"
#include "Gui/Screens/CharacterSheetScreen.h"
#include "Gui/Screens/ChestScreen.h"
#include "Gui/Screens/ConsoleScreen.h"
#include "Gui/Screens/CraftingScreen.h"
#include "Gui/Screens/CreativePaletteScreen.h"
#include "Gui/Screens/DeathScreen.h"
#include "Gui/Screens/HudOverlayExtras.h"
#include "Gui/Screens/InGameHudScreen.h"
#include "Gui/Screens/NpcInteractionScreen.h"
#include "Gui/Screens/PlayerWindowScreen.h"
#include "Gui/Screens/WorldGenPaletteScreen.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiPopupMenu.h"
#include "Gui/Widgets/GuiSlot.h"
#include "Gui/Widgets/GuiTextInput.h"
#include "Gui/Widgets/GuiWidget.h"
#include "Render/Camera/Camera.h"
#include "Render/Engine/GeometryEngine.h"
#include "World/Core/World.h"
#ifdef __ANDROID__
#include "App/Platform/TouchInputBridge.h"
#include "Gui/Widgets/GuiTouchControls.h"
#endif

#include <algorithm>
#include <cmath>
#include <functional>

namespace cutum
{

namespace
{

void PostUiCloseAudio()
{
  UAudioEvent close;
  close.Kind = AudioEventKind::UiClose;
  UAudioApi::Post(close);
}

void ClearWidgetPress(UGuiWidget *widget)
{
  if (auto *button = dynamic_cast<UGuiButton *>(widget))
  {
    button->ClearPressState();
  }
  if (auto *slot = dynamic_cast<UGuiSlot *>(widget))
  {
    slot->ClearPressState();
  }
}

} // namespace

UOverlayManager::UOverlayManager() = default;
UOverlayManager::~UOverlayManager() = default;

bool UOverlayManager::IsOpen(OverlayId id) const noexcept
{
  return OpenFlags[Index(id)];
}

void UOverlayManager::SetOpen(OverlayId id, bool open) noexcept
{
  OpenFlags[Index(id)] = open;
}

bool UOverlayManager::IsAnyOpen() const noexcept
{
  return std::any_of(OpenFlags.begin(), OpenFlags.end(),
                     [](bool open) { return open; });
}

OverlayProbeSnapshot UOverlayManager::CaptureProbeSnapshot() const noexcept
{
  OverlayProbeSnapshot snap;
  snap.ConsoleOpen = IsOpen(OverlayId::Console);
  snap.PaletteOpen = IsOpen(OverlayId::Palette);
  snap.SuppressConsoleToggleChar = SuppressConsoleToggleChar;
  return snap;
}

void UOverlayManager::RestoreProbeSnapshot(
    const OverlayProbeSnapshot &snapshot) noexcept
{
  SetOpen(OverlayId::Console, snapshot.ConsoleOpen);
  SetOpen(OverlayId::Palette, snapshot.PaletteOpen);
  SuppressConsoleToggleChar = snapshot.SuppressConsoleToggleChar;
}

void UOverlayManager::CloseOverlay(OverlayId id, bool postCloseAudio)
{
  const bool wasOpen = IsOpen(id);
  SetOpen(id, false);
  if (postCloseAudio && wasOpen)
  {
    PostUiCloseAudio();
  }
  switch (id)
  {
  case OverlayId::Console:
    SuppressConsoleToggleChar = false;
    CancelCapture(OverlayPointerCapture::Console);
    if (ConsoleScreen)
    {
      ConsoleScreen->SetVisible(false);
    }
    break;
  case OverlayId::Palette:
    CancelCapture(OverlayPointerCapture::Palette);
    if (PaletteScreen)
    {
      PaletteScreen->SetVisible(false);
    }
    break;
  case OverlayId::WorldGen:
    CancelCapture(OverlayPointerCapture::WorldGen);
    if (WorldGenScreen)
    {
      WorldGenScreen->SetPointerPressed(false);
      WorldGenScreen->SetVisible(false);
    }
    break;
  case OverlayId::CharacterSheet:
    CancelCapture(OverlayPointerCapture::CharacterSheet);
    if (CharacterSheetScreen)
    {
      CharacterSheetScreen->SetVisible(false);
    }
    break;
  case OverlayId::Crafting:
    CancelCapture(OverlayPointerCapture::Crafting);
    if (CraftingScreen)
    {
      CraftingScreen->SetVisible(false);
    }
    break;
  case OverlayId::Anvil:
    CancelCapture(OverlayPointerCapture::Anvil);
    if (AnvilScreen)
    {
      AnvilScreen->SetVisible(false);
    }
    break;
  case OverlayId::Chest:
    CancelCapture(OverlayPointerCapture::Chest);
    ChestViewModel.ReleaseLock();
    if (ChestScreen)
    {
      ChestScreen->SetVisible(false);
    }
    break;
  case OverlayId::NpcInteraction:
    CancelCapture(OverlayPointerCapture::NpcInteraction);
    NpcInteractionViewModel.ReleaseDialog();
    if (NpcInteractionScreen)
    {
      NpcInteractionScreen->SetVisible(false);
    }
    break;
  case OverlayId::Death:
    CancelCapture(OverlayPointerCapture::Death);
    if (DeathScreen)
    {
      DeathScreen->SetVisible(false);
    }
    break;
  case OverlayId::ItemLab:
    ItemLabScreen = nullptr;
    break;
  case OverlayId::Count:
    break;
  }
}

void UOverlayManager::CloseWorldMenuOverlays() noexcept
{
  SetOpen(OverlayId::Console, false);
  SuppressConsoleToggleChar = false;
  SetOpen(OverlayId::Palette, false);
}

void UOverlayManager::CloseAllInGameOverlays(UGameSession *session)
{
  SetOpen(OverlayId::Console, false);
  SuppressConsoleToggleChar = false;
  SetOpen(OverlayId::Palette, false);
  CloseOverlay(OverlayId::WorldGen);
  SetOpen(OverlayId::CharacterSheet, false);
  CloseOverlay(OverlayId::Crafting);
  CloseOverlay(OverlayId::Anvil);
  CloseOverlay(OverlayId::Chest);
  CloseOverlay(OverlayId::NpcInteraction);
  if (PaletteScreen)
  {
    if (std::find(PointerCaptures.begin(), PointerCaptures.end(),
                  OverlayPointerCapture::Palette) != PointerCaptures.end())
    {
      if (auto *slot = dynamic_cast<UGuiSlot *>(PressedWidget))
      {
        slot->ClearPressState();
      }
      PressedWidget = nullptr;
      std::replace(PointerCaptures.begin(), PointerCaptures.end(),
                   OverlayPointerCapture::Palette,
                   OverlayPointerCapture::None);
      if (session)
      {
        session->CancelDrag();
      }
    }
    PaletteScreen->SetPointerPressed(false);
    PaletteScreen->SetVisible(false);
  }
  SetDeathOverlayVisible(false);
  if (CharacterSheetScreen)
  {
    CharacterSheetScreen->SetVisible(false);
  }
}

OverlayEscapeResult UOverlayManager::HandleEscapeKey()
{
  OverlayEscapeResult result;
  if (IsOpen(OverlayId::Console) && ConsoleScreen &&
      ConsoleScreen->IsPopupOpen())
  {
    if (OverlayPopup)
    {
      OverlayPopup->Close();
    }
    result.Handled = true;
    return result;
  }
  if (IsOpen(OverlayId::Console))
  {
    CloseOverlay(OverlayId::Console, true);
    result.Handled = true;
    result.ClearGameplayKeys = true;
    result.ClearGuiInput = true;
    result.SyncCursor = true;
    return result;
  }
  if (ControlsHelpVisible)
  {
    ControlsHelpVisible = false;
    result.Handled = true;
    return result;
  }
  if (IsOpen(OverlayId::Palette))
  {
    CloseOverlay(OverlayId::Palette, true);
    result.Handled = true;
    result.ClearGuiInput = true;
    result.SyncCursor = true;
    return result;
  }
  if (IsOpen(OverlayId::WorldGen))
  {
    CloseOverlay(OverlayId::WorldGen, true);
    result.Handled = true;
    result.ClearGuiInput = true;
    result.SyncCursor = true;
    return result;
  }
  if (IsOpen(OverlayId::CharacterSheet))
  {
    CloseOverlay(OverlayId::CharacterSheet);
    result.Handled = true;
    result.ClearGuiInput = true;
    result.SyncCursor = true;
    return result;
  }
  if (IsOpen(OverlayId::Crafting))
  {
    CloseOverlay(OverlayId::Crafting);
    result.Handled = true;
    result.ClearGuiInput = true;
    result.SyncCursor = true;
    return result;
  }
  if (IsOpen(OverlayId::Anvil))
  {
    CloseOverlay(OverlayId::Anvil);
    result.Handled = true;
    result.ClearGuiInput = true;
    result.SyncCursor = true;
    return result;
  }
  if (IsOpen(OverlayId::Chest))
  {
    CloseOverlay(OverlayId::Chest);
    result.Handled = true;
    result.ClearGuiInput = true;
    result.SyncCursor = true;
    return result;
  }
  if (IsOpen(OverlayId::NpcInteraction))
  {
    CloseOverlay(OverlayId::NpcInteraction);
    result.Handled = true;
    result.ClearGuiInput = true;
    result.SyncCursor = true;
    return result;
  }
  result.OpenMainMenu = true;
  return result;
}

void UOverlayManager::OpenPlayerWindow(UWorld *world, UGameSession *session,
                                       int section)
{
  if (!world || !session)
  {
    return;
  }
  session->CancelDrag();
  session->ClearPendingAssignment();
  const bool catalog =
      section == 4 && world->GetGameMode() == WorldGameMode::Creative;
  if (PlayerWindowScreen)
  {
    PlayerWindowScreen->SelectSection(catalog ? 4 : std::clamp(section, 0, 3));
  }
  SetOpen(OverlayId::Palette, catalog);
  SetOpen(OverlayId::CharacterSheet, !catalog);
  CloseOverlay(OverlayId::WorldGen);
  CloseOverlay(OverlayId::Crafting);
  CloseOverlay(OverlayId::Anvil);
  CloseOverlay(OverlayId::Chest);
  CloseOverlay(OverlayId::NpcInteraction);
}

void UOverlayManager::OpenCrafting(UWorld *world)
{
  if (!CraftingScreen)
  {
    return;
  }
  if (CraftingViewModel.GetWorld() != world)
  {
    CraftingViewModel.SetWorld(world);
    CraftingScreen->ResetForWorldChange();
  }
  SetOpen(OverlayId::Crafting, true);
  CloseOverlay(OverlayId::Anvil);
  CloseOverlay(OverlayId::Palette);
  CloseOverlay(OverlayId::WorldGen);
  CloseOverlay(OverlayId::CharacterSheet);
  CraftingScreen->SetVisible(true);
}

void UOverlayManager::OpenAnvil(UWorld *world)
{
  if (!AnvilScreen)
  {
    return;
  }
  if (AnvilViewModel.GetWorld() != world)
  {
    AnvilViewModel.SetWorld(world);
    AnvilScreen->ResetForWorldChange();
  }
  SetOpen(OverlayId::Anvil, true);
  CloseOverlay(OverlayId::Crafting);
  CloseOverlay(OverlayId::Chest);
  CloseOverlay(OverlayId::NpcInteraction);
  CloseOverlay(OverlayId::Palette);
  CloseOverlay(OverlayId::WorldGen);
  CloseOverlay(OverlayId::CharacterSheet);
  AnvilScreen->SetVisible(true);
}

bool UOverlayManager::OpenChest(UWorld *world, uint64_t playerId,
                                const glm::ivec3 &chestPos)
{
  if (!ChestScreen || !world)
    return false;
  if (ChestViewModel.GetWorld() != world)
  {
    ChestViewModel.SetWorld(world);
    ChestScreen->ResetForWorldChange();
  }
  if (!ChestViewModel.OpenSession(playerId, chestPos))
    return false;
  SetOpen(OverlayId::Chest, true);
  CloseOverlay(OverlayId::Crafting);
  CloseOverlay(OverlayId::Anvil);
  CloseOverlay(OverlayId::NpcInteraction);
  CloseOverlay(OverlayId::Palette);
  CloseOverlay(OverlayId::WorldGen);
  CloseOverlay(OverlayId::CharacterSheet);
  ChestScreen->SetVisible(true);
  return true;
}

void UOverlayManager::OpenNpcInteraction(UWorld *world, uint64_t playerId,
                                         uint64_t npcId)
{
  if (!NpcInteractionScreen || !world)
  {
    return;
  }
  if (NpcInteractionViewModel.GetWorld() != world)
  {
    NpcInteractionViewModel.SetWorld(world);
    NpcInteractionScreen->ResetForWorldChange();
  }
  NpcInteractionViewModel.SetSessionTargets(playerId, npcId);
  world->SetActiveDialogNpc(npcId, playerId);
  SetOpen(OverlayId::NpcInteraction, true);
  CloseOverlay(OverlayId::Crafting);
  CloseOverlay(OverlayId::Anvil);
  CloseOverlay(OverlayId::Chest);
  CloseOverlay(OverlayId::Palette);
  CloseOverlay(OverlayId::WorldGen);
  CloseOverlay(OverlayId::CharacterSheet);
  NpcInteractionScreen->SetVisible(true);
}

void UOverlayManager::OpenWorldGen()
{
  if (!WorldGenScreen)
  {
    return;
  }
  SetOpen(OverlayId::WorldGen, true);
  CloseOverlay(OverlayId::Palette);
  CloseOverlay(OverlayId::CharacterSheet);
  WorldGenScreen->SetVisible(true);
}

void UOverlayManager::ToggleCharacterSheet(UGuiContext *gui)
{
  const bool next = !IsOpen(OverlayId::CharacterSheet);
  SetOpen(OverlayId::CharacterSheet, next);
  if (next)
  {
    CloseOverlay(OverlayId::Palette);
    CloseOverlay(OverlayId::WorldGen);
  }
  else if (gui)
  {
    gui->ClearInputState();
  }
  if (CharacterSheetScreen)
  {
    CharacterSheetScreen->SetVisible(next);
    if (next)
    {
      CharacterSheetScreen->SetSection(1);
    }
  }
}

void UOverlayManager::ToggleConsole(UGuiContext *gui,
                                    bool &needsClearGameplayKeys)
{
  const bool next = !IsOpen(OverlayId::Console);
  SetOpen(OverlayId::Console, next);
#if defined(__ANDROID__)
  if (next && HudScreen)
  {
    HudScreen->ReleaseTouchCaptures();
  }
#endif
  if (ConsoleScreen)
  {
    ConsoleScreen->SetVisible(next);
  }
  if (next)
  {
    ControlsHelpVisible = false;
    needsClearGameplayKeys = true;
    SuppressConsoleToggleChar = true;
  }
  else
  {
    SuppressConsoleToggleChar = false;
    if (gui)
    {
      gui->ClearInputState();
    }
  }
}

void UOverlayManager::OpenConsoleWithPrefix(UGuiContext *gui,
                                            const std::string &prefix,
                                            bool closeOnSubmit,
                                            bool &needsClearGameplayKeys)
{
  SetOpen(OverlayId::Console, true);
  ControlsHelpVisible = false;
#if defined(__ANDROID__)
  if (HudScreen)
  {
    HudScreen->ReleaseTouchCaptures();
  }
#endif
  if (ConsoleScreen)
  {
    ConsoleScreen->OpenWithPrefix(prefix, closeOnSubmit);
  }
  needsClearGameplayKeys = true;
  SuppressConsoleToggleChar = true;
  (void)gui;
}

void UOverlayManager::SetDeathOverlayVisible(bool visible)
{
  if (DeathScreen)
  {
    DeathScreen->SetVisible(visible);
  }
  SetOpen(OverlayId::Death, visible && bool(DeathScreen));
}

void UOverlayManager::UpdateDeathOverlay(UWorld *world, bool &needsSyncCursor)
{
  if (!world || !world->IsPlayerDead())
  {
    DeathSpectating = false;
    if (IsOpen(OverlayId::Death))
    {
      SetDeathOverlayVisible(false);
      needsSyncCursor = true;
    }
    return;
  }
  if (!DeathScreen || IsOpen(OverlayId::Death) || DeathSpectating)
  {
    return;
  }
  DeathScreen->SetHardcore(world->IsHardcoreDead());
  if (const UCreature *player = world->GetControlledCreature())
  {
    const glm::vec3 pos = player->GetFeetPosition();
    DeathScreen->SetCauseWithCoords(
        world->GetLastDeathCause(), static_cast<int>(std::floor(pos.x)),
        static_cast<int>(std::floor(pos.y)),
        static_cast<int>(std::floor(pos.z)));
  }
  else
  {
    DeathScreen->SetCause(world->GetLastDeathCause());
  }
  SetDeathOverlayVisible(true);
  needsSyncCursor = true;
}

void UOverlayManager::BuildDeathOverlay(UApplication &app, UGuiContext &gui)
{
  auto screen = std::make_unique<UDeathScreen>(app);
  screen->OnAttach(gui);
  screen->Build(gui);
  CancelCapture(OverlayPointerCapture::Death);
  DeathScreen = std::move(screen);
  SetOpen(OverlayId::Death, false);
  DeathSpectating = false;
}

void UOverlayManager::BuildWorldGenOverlay(UWorld *world, UGameSession *session,
                                           UGuiContext &gui,
                                           IUGuiIconSource *icons,
                                           UContentPreviewRenderer *preview)
{
  WorldGenViewModel.SetWorld(world);
  auto screen = std::make_unique<UWorldGenPaletteScreen>(
      &WorldGenViewModel, &session->GetContentCatalog(), icons, preview);
  screen->OnAttach(gui);
  screen->Build(gui);
  CloseOverlay(OverlayId::WorldGen);
  WorldGenScreen = std::move(screen);
}

void UOverlayManager::BuildAllInGameOverlays(
    UApplication &app, UGuiContext &gui, UGameSession *session, UWorld *world,
    IUGuiIconSource *icons, UContentPreviewRenderer *preview,
    UCreaturePreviewRenderer *creaturePreview, UTouchInputBridge *touchBridge)
{
  auto hud =
      std::make_unique<UInGameHudScreen>(session, &gui.GetTheme(), icons);
#if defined(__ANDROID__)
  if (touchBridge)
  {
    hud->ConfigureTouchControls(
        touchBridge, [&app]() { app.OpenMenuFromGame(); },
        [&app]()
        {
          app.CancelTouchInput();
          UInputRouter::ToggleInventory(app);
        },
        [&app]()
        {
          const bool next = !app.GetOverlays().IsOpen(OverlayId::Console);
          app.GetOverlays().SetOpen(OverlayId::Console, next);
          if (next)
          {
            app.CancelTouchInput();
          }
          if (auto *console = app.GetOverlays().Console())
          {
            console->SetVisible(next);
          }
          if (next)
          {
            app.ClearGameplayKeyboard();
          }
          app.SyncCursorVisibility();
        },
        [&app]() { app.TryToggleFlightOnJumpPress(); },
        TouchIsoControlCallbacks{
            [world]() -> bool
            {
              if (!world)
              {
                return false;
              }
              if (auto cam = world->GetCurrentUserCamera())
              {
                return cam->IsIsometricProjection();
              }
              return false;
            },
            [world](int steps)
            {
              if (world)
              {
                if (auto cam = world->GetCurrentUserCamera())
                {
                  cam->SnapIsoCameraYaw(steps);
                }
              }
            },
            [world](float scroll)
            {
              if (world)
              {
                if (auto cam = world->GetCurrentUserCamera())
                {
                  cam->UpdateMouseScroll(0.0, static_cast<double>(scroll));
                }
              }
            },
            [&app, world]()
            {
              if (world)
              {
                if (auto cam = world->GetCurrentUserCamera())
                {
                  cam->CyclePerspective();
                  app.ShowInteractionMessage(
                      cam->GetViewController().ViewLabel(*cam), 1.5f);
                  if (auto *h = app.GetOverlays().Hud())
                  {
                    h->InvalidateTouchControlsLayout();
                  }
                }
              }
            },
            [&app](PlayerItemAction action)
            { UInputRouter::RouteItemAction(app, action); }});
  }
#else
  (void)touchBridge;
#endif
  hud->OnAttach(gui);
  hud->Build(gui);
#if defined(__ANDROID__)
  if (HudScreen)
  {
    app.CancelTouchInput();
  }
#endif
  HudScreen = std::move(hud);

  auto popup = std::make_unique<UGuiPopupMenu>(&gui.GetTheme());
  auto console = std::make_unique<UConsoleScreen>(session);
  console->OnAttach(gui);
  console->Build(gui);
  console->AttachPopup(popup.get());
  console->SetVisible(false);
  OverlayPopup = std::move(popup);
  ConsoleScreen = std::move(console);

  auto palette = std::make_unique<UCreativePaletteScreen>(
      &session->GetContentCatalog(), session, icons, preview);
  palette->OnAttach(gui);
  palette->Build(gui);
  palette->SetVisible(false);

  CraftingViewModel.SetWorld(world);
  auto crafting =
      std::make_unique<UCraftingScreen>(&CraftingViewModel, icons);
  crafting->OnAttach(gui);
  crafting->Build(gui);
  CloseOverlay(OverlayId::Crafting);
  CraftingScreen = std::move(crafting);

  AnvilViewModel.SetWorld(world);
  auto anvil = std::make_unique<UAnvilScreen>(&AnvilViewModel, icons);
  anvil->OnAttach(gui);
  anvil->Build(gui);
  CloseOverlay(OverlayId::Anvil);
  AnvilScreen = std::move(anvil);

  ChestViewModel.SetWorld(world);
  ChestViewModel.SetOnRequestClose([&app]() { app.CloseChestScreen(); });
  auto chestScreen = std::make_unique<UChestScreen>(&ChestViewModel);
  chestScreen->OnAttach(gui);
  chestScreen->Build(gui);
  CloseOverlay(OverlayId::Chest);
  ChestScreen = std::move(chestScreen);

  NpcInteractionViewModel.SetWorld(world);
  NpcInteractionViewModel.SetOnRequestClose(
      [&app]() { app.CloseNpcInteractionScreen(); });
  auto npcScreen =
      std::make_unique<UNpcInteractionScreen>(&NpcInteractionViewModel);
  npcScreen->OnAttach(gui);
  npcScreen->Build(gui);
  CloseOverlay(OverlayId::NpcInteraction);
  NpcInteractionScreen = std::move(npcScreen);

  BuildDeathOverlay(app, gui);

  auto character =
      std::make_unique<UCharacterSheetScreen>(session, creaturePreview, icons);
  character->OnAttach(gui);
  character->Build(gui);
  character->SetVisible(false);
  auto playerWindow = std::make_unique<UPlayerWindowScreen>(
      session, character.get(), palette.get(), icons);
  playerWindow->OnAttach(gui);
  playerWindow->Build(gui);
  character->SetVisible(false);
  CancelCapture(OverlayPointerCapture::CharacterSheet);
  CancelCapture(OverlayPointerCapture::Palette);
  PlayerWindowScreen = std::move(playerWindow);
  CharacterSheetScreen = std::move(character);
  PaletteScreen = std::move(palette);

  BuildWorldGenOverlay(world, session, gui, icons, preview);
}

void UOverlayManager::NotifyAllMetricsChanged(const GuiMetrics &metrics)
{
  if (HudScreen)
  {
    HudScreen->OnMetricsChanged(metrics);
  }
  if (ConsoleScreen)
  {
    ConsoleScreen->OnMetricsChanged(metrics);
  }
  if (PlayerWindowScreen)
  {
    PlayerWindowScreen->OnMetricsChanged(metrics);
  }
  else if (PaletteScreen)
  {
    PaletteScreen->OnMetricsChanged(metrics);
  }
  if (CraftingScreen)
  {
    CraftingScreen->OnMetricsChanged(metrics);
  }
  if (AnvilScreen)
  {
    AnvilScreen->OnMetricsChanged(metrics);
  }
  if (ChestScreen)
  {
    ChestScreen->OnMetricsChanged(metrics);
  }
  if (NpcInteractionScreen)
  {
    NpcInteractionScreen->OnMetricsChanged(metrics);
  }
  if (DeathScreen)
  {
    DeathScreen->OnMetricsChanged(metrics);
  }
  if (WorldGenScreen)
  {
    WorldGenScreen->OnMetricsChanged(metrics);
  }
}

void UOverlayManager::UpdateAll(double dt, UWorld *world, const UiSettings &ui,
                                bool &needsSyncCursor)
{
  if (HudScreen)
  {
    HudScreen->SetInteractionKeys(ui.GrabKey, ui.ThrowKey);
    HudScreen->SetHudSettings(ui.VitalsLayout, ui.VitalsStyle,
                              ui.ShowHudWorldMeta);
    HudScreen->Update(dt);
  }
  if (ConsoleScreen)
  {
    ConsoleScreen->Update(dt);
  }
  if (PlayerWindowScreen &&
      (IsOpen(OverlayId::Palette) || IsOpen(OverlayId::CharacterSheet)))
  {
    PlayerWindowScreen->SelectSection(
        IsOpen(OverlayId::Palette) ? 4 : CharacterSheetScreen->GetSection());
    PlayerWindowScreen->Update(dt);
  }
  if (PaletteScreen)
  {
    PaletteScreen->Update(dt);
  }
  if (IsOpen(OverlayId::Crafting) && CraftingScreen)
  {
    CraftingScreen->Update(dt);
  }
  if (IsOpen(OverlayId::Anvil) && AnvilScreen)
  {
    AnvilScreen->Update(dt);
  }
  if (IsOpen(OverlayId::Chest) && ChestScreen)
  {
    ChestScreen->Update(dt);
  }
  if (IsOpen(OverlayId::NpcInteraction) && NpcInteractionScreen)
  {
    NpcInteractionScreen->Update(dt);
  }
  UpdateDeathOverlay(world, needsSyncCursor);
  if (IsOpen(OverlayId::Death) && DeathScreen)
  {
    DeathScreen->Update(dt);
  }
  if (WorldGenScreen)
  {
    WorldGenScreen->Update(dt);
  }
  if (IsOpen(OverlayId::CharacterSheet) && CharacterSheetScreen)
  {
    CharacterSheetScreen->Update(dt);
  }
}

void UOverlayManager::RenderAll(UGuiContext &gui, UGeometryEngine *geometry,
                                int width, int height, int insetL, int insetT,
                                int insetR, int insetB,
                                bool minimalOverlayForBench,
                                const UGameSession *session,
                                const UWorld *world, const UiSettings *ui)
{
  const auto notifyViewport = [&](UGuiScreenBase *screen)
  {
    if (screen)
    {
      screen->SetViewportInsets(insetL, insetT, insetR, insetB);
      screen->OnViewportChanged(width, height);
    }
  };

  if (HudScreen && HudScreen->GetRoot() && !minimalOverlayForBench)
  {
    if (geometry)
    {
      geometry->RenderGameplayFeedback(width, height);
    }
    HudScreen->SyncSlotIcons();
    notifyViewport(HudScreen.get());
    gui.RenderOverlay(*HudScreen->GetRoot(), width, height, false);
    if (ui && ui->ShowFps && !ui->ShowPerformance &&
        (!geometry || !geometry->GetShowPerformance()) && world)
    {
      HudOverlayExtras::RenderFpsCounter(gui, world->GetWallFrameDelta(), world,
                                         width, height, insetR, insetT);
    }
    if (!IsOpen(OverlayId::Console) && !IsOpen(OverlayId::Death))
    {
      HudOverlayExtras::RenderHudChatFeed(gui, session, width, height, insetL,
                                          insetB, HudScreen->GetChatAnchorY());
      if (!ControlsHelpVisible && (!ui || ui->ShowF1Hint))
      {
        HudOverlayExtras::RenderBottomF1Hint(gui, width, height, insetB);
      }
    }
  }
  if ((IsOpen(OverlayId::Palette) || IsOpen(OverlayId::CharacterSheet)) &&
      PlayerWindowScreen)
  {
    auto *root = GetPlayerWindowRoot();
    notifyViewport(PlayerWindowScreen.get());
    if (IsOpen(OverlayId::Palette) && PaletteScreen)
    {
      PaletteScreen->RenderPreview();
    }
    if (root)
    {
      gui.RenderOverlay(*root, width, height, false);
    }
  }
  if (IsOpen(OverlayId::Crafting) && CraftingScreen &&
      CraftingScreen->GetRoot())
  {
    notifyViewport(CraftingScreen.get());
    gui.RenderOverlay(*CraftingScreen->GetRoot(), width, height, false);
  }
  if (IsOpen(OverlayId::Anvil) && AnvilScreen && AnvilScreen->GetRoot())
  {
    notifyViewport(AnvilScreen.get());
    gui.RenderOverlay(*AnvilScreen->GetRoot(), width, height, false);
  }
  if (IsOpen(OverlayId::Chest) && ChestScreen && ChestScreen->GetRoot())
  {
    notifyViewport(ChestScreen.get());
    gui.RenderOverlay(*ChestScreen->GetRoot(), width, height, false);
  }
  if (IsOpen(OverlayId::NpcInteraction) && NpcInteractionScreen &&
      NpcInteractionScreen->GetRoot())
  {
    notifyViewport(NpcInteractionScreen.get());
    gui.RenderOverlay(*NpcInteractionScreen->GetRoot(), width, height, false);
  }
  if (IsOpen(OverlayId::WorldGen) && WorldGenScreen &&
      WorldGenScreen->GetRoot())
  {
    notifyViewport(WorldGenScreen.get());
    WorldGenScreen->RenderPreview();
    gui.RenderOverlay(*WorldGenScreen->GetRoot(), width, height, false);
  }
  if (ControlsHelpVisible && !minimalOverlayForBench &&
      !IsOpen(OverlayId::Death) && !IsOpen(OverlayId::Console))
  {
    const bool creativeMode =
        !world || world->GetGameMode() == WorldGameMode::Creative;
    HudOverlayExtras::RenderControlsHelpOverlay(gui, ui, creativeMode, width,
                                                height);
  }
  if (IsOpen(OverlayId::Console) && ConsoleScreen && ConsoleScreen->GetRoot())
  {
    notifyViewport(ConsoleScreen.get());
    gui.RenderOverlay(*ConsoleScreen->GetRoot(), width, height, false);
  }
  if (OverlayPopup && OverlayPopup->IsOpen())
  {
    auto &renderer = gui.GetRenderer();
    renderer.BeginFrame(width, height);
    OverlayPopup->Draw(renderer);
    renderer.EndFrame();
  }
  if (IsOpen(OverlayId::Death) && DeathScreen && DeathScreen->GetRoot())
  {
    auto &renderer = gui.GetRenderer();
    renderer.BeginFrame(width, height);
    renderer.DrawFilledRect({0, 0, width, height},
                            glm::vec4(0.14f, 0.02f, 0.02f, 0.56f));
    renderer.EndFrame();
    notifyViewport(DeathScreen.get());
    gui.RenderOverlay(*DeathScreen->GetRoot(), width, height, false);
  }
#if defined(__ANDROID__)
  if (HudScreen &&
      (IsOpen(OverlayId::Palette) || IsOpen(OverlayId::WorldGen) ||
       IsOpen(OverlayId::Crafting) || IsOpen(OverlayId::Anvil)))
  {
    HudScreen->RenderTouchControlsOverlay(gui, width, height);
  }
#endif
}

int UOverlayManager::NormalizePointer(int pointerId) const noexcept
{
  if (pointerId < 0)
  {
    return 0;
  }
  if (pointerId >= kMaxOverlayPointers)
  {
    return kMaxOverlayPointers - 1;
  }
  return pointerId;
}

bool UOverlayManager::HasAnyCapture() const noexcept
{
  return std::any_of(PointerCaptures.begin(), PointerCaptures.end(),
                     [](OverlayPointerCapture c)
                     { return c != OverlayPointerCapture::None; });
}

void UOverlayManager::CancelCapture(OverlayPointerCapture capture)
{
  const auto captured =
      std::find(PointerCaptures.begin(), PointerCaptures.end(), capture);
  if (captured != PointerCaptures.end())
  {
    ClearWidgetPress(PressedWidget);
    PressedWidget = nullptr;
    std::replace(captured, PointerCaptures.end(), capture,
                 OverlayPointerCapture::None);
  }
}

void UOverlayManager::ClearAllCapturesAndPressed()
{
  ClearWidgetPress(PressedWidget);
  PressedWidget = nullptr;
#if defined(__ANDROID__)
  HudTouches.fill(nullptr);
#endif
  PointerCaptures.fill(OverlayPointerCapture::None);
}

UGuiWidget *UOverlayManager::GetPlayerWindowRoot() const
{
  if (!PlayerWindowScreen)
  {
    return nullptr;
  }
  PlayerWindowScreen->SelectSection(
      IsOpen(OverlayId::Palette) ? 4 : CharacterSheetScreen->GetSection());
  return PlayerWindowScreen->GetRoot();
}

UGuiWidget *UOverlayManager::RouteRootDown(UGuiWidget *root,
                                           const GuiMouseEvent &event,
                                           IUGuiRenderer &renderer)
{
  if (!root)
  {
    return nullptr;
  }
  UGuiWidget *hit = root->HitTest(event.X, event.Y);
  if (!hit)
  {
    return nullptr;
  }
  std::function<void(UGuiWidget *)> focusText = [&](UGuiWidget *node)
  {
    if (!node)
    {
      return;
    }
    if (auto *input = dynamic_cast<UGuiTextInput *>(node))
    {
      input->SetFocused(node == hit);
    }
    for (const auto &child : node->GetChildren())
    {
      focusText(child.get());
    }
  };
  focusText(root);
  if (PlayerWindowScreen && root == PlayerWindowScreen->GetRoot())
  {
    if (CharacterSheetScreen)
    {
      focusText(CharacterSheetScreen->GetRoot());
    }
    if (PaletteScreen)
    {
      focusText(PaletteScreen->GetRoot());
    }
  }
  if (auto *input = dynamic_cast<UGuiTextInput *>(hit))
  {
    return input->PointerDown(event, renderer) ? hit : nullptr;
  }
  if (!root->OnMouseDown(event))
  {
    return nullptr;
  }
  return hit;
}

bool UOverlayManager::RoutePointerDown(const GuiMouseEvent &event,
                                       IUGuiRenderer &renderer)
{
  const int pointerIndex = NormalizePointer(event.PointerId);
  PressedWidget = nullptr;
#if defined(__ANDROID__)
  if (!IsOpen(OverlayId::Death) && HudScreen &&
      HudScreen->HitTestTouchControls(event.X, event.Y))
  {
    if (UGuiWidget *hit = RouteRootDown(HudScreen->GetRoot(), event, renderer))
    {
      PointerCaptures[pointerIndex] = OverlayPointerCapture::Hud;
      HudTouches[pointerIndex] = hit;
      return true;
    }
  }
#endif
  auto tryOverlay = [&](OverlayId id, UGuiWidget *root,
                        OverlayPointerCapture capture) -> bool
  {
    if (!IsOpen(id) || !root)
    {
      return false;
    }
    if (UGuiWidget *hit = RouteRootDown(root, event, renderer))
    {
      PointerCaptures[pointerIndex] = capture;
      PressedWidget = hit;
      return true;
    }
    return false;
  };
  if (tryOverlay(OverlayId::Death, DeathScreen ? DeathScreen->GetRoot() : nullptr,
                 OverlayPointerCapture::Death))
  {
    return true;
  }
  if (tryOverlay(OverlayId::WorldGen,
                 WorldGenScreen ? WorldGenScreen->GetRoot() : nullptr,
                 OverlayPointerCapture::WorldGen))
  {
    WorldGenScreen->SetPointerPressed(true);
    return true;
  }
  if (tryOverlay(OverlayId::Palette, GetPlayerWindowRoot(),
                 OverlayPointerCapture::Palette))
  {
    return true;
  }
  if (tryOverlay(OverlayId::Crafting,
                 CraftingScreen ? CraftingScreen->GetRoot() : nullptr,
                 OverlayPointerCapture::Crafting))
  {
    CraftingScreen->SetPointerPressed(true);
    return true;
  }
  if (tryOverlay(OverlayId::Anvil,
                 AnvilScreen ? AnvilScreen->GetRoot() : nullptr,
                 OverlayPointerCapture::Anvil))
  {
    return true;
  }
  if (tryOverlay(OverlayId::Chest,
                 ChestScreen ? ChestScreen->GetRoot() : nullptr,
                 OverlayPointerCapture::Chest))
  {
    return true;
  }
  if (tryOverlay(OverlayId::NpcInteraction,
                 NpcInteractionScreen ? NpcInteractionScreen->GetRoot()
                                      : nullptr,
                 OverlayPointerCapture::NpcInteraction))
  {
    return true;
  }
  if (tryOverlay(OverlayId::CharacterSheet,
                 CharacterSheetScreen ? GetPlayerWindowRoot() : nullptr,
                 OverlayPointerCapture::CharacterSheet))
  {
    return true;
  }
  if (tryOverlay(OverlayId::Console,
                 ConsoleScreen ? ConsoleScreen->GetRoot() : nullptr,
                 OverlayPointerCapture::Console))
  {
    return true;
  }
  if (IsOpen(OverlayId::Palette) || IsOpen(OverlayId::CharacterSheet))
  {
    return true;
  }
  if (UGuiWidget *hit = RouteRootDown(HudScreen ? HudScreen->GetRoot() : nullptr,
                                      event, renderer))
  {
    PointerCaptures[pointerIndex] = OverlayPointerCapture::Hud;
#if defined(__ANDROID__)
    HudTouches[pointerIndex] = hit;
#else
    PressedWidget = hit;
#endif
    return true;
  }
  return false;
}

bool UOverlayManager::RouteCapturedMove(const GuiMouseEvent &event,
                                        int pointerId)
{
  const int pointerIndex = NormalizePointer(pointerId);
  const OverlayPointerCapture capture = PointerCaptures[pointerIndex];
  if (capture == OverlayPointerCapture::None)
  {
    return false;
  }
  auto route = [&](UGuiWidget *root) -> bool
  { return root && root->OnMouseMove(event); };
  switch (capture)
  {
  case OverlayPointerCapture::Palette:
    return IsOpen(OverlayId::Palette) && route(GetPlayerWindowRoot());
  case OverlayPointerCapture::Console:
    return IsOpen(OverlayId::Console) && ConsoleScreen &&
           route(ConsoleScreen->GetRoot());
  case OverlayPointerCapture::WorldGen:
    return IsOpen(OverlayId::WorldGen) && WorldGenScreen &&
           route(WorldGenScreen->GetRoot());
  case OverlayPointerCapture::Hud:
    return route(HudScreen ? HudScreen->GetRoot() : nullptr);
  case OverlayPointerCapture::CharacterSheet:
    return IsOpen(OverlayId::CharacterSheet) && CharacterSheetScreen &&
           route(GetPlayerWindowRoot());
  case OverlayPointerCapture::Crafting:
    return IsOpen(OverlayId::Crafting) && CraftingScreen &&
           route(CraftingScreen->GetRoot());
  case OverlayPointerCapture::Anvil:
    return IsOpen(OverlayId::Anvil) && AnvilScreen &&
           route(AnvilScreen->GetRoot());
  case OverlayPointerCapture::Chest:
    return IsOpen(OverlayId::Chest) && ChestScreen &&
           route(ChestScreen->GetRoot());
  case OverlayPointerCapture::NpcInteraction:
    return IsOpen(OverlayId::NpcInteraction) && NpcInteractionScreen &&
           route(NpcInteractionScreen->GetRoot());
  case OverlayPointerCapture::Death:
  case OverlayPointerCapture::None:
    return false;
  }
  return false;
}

bool UOverlayManager::RouteHoverMove(const GuiMouseEvent &event)
{
  auto routeMove = [&](UGuiWidget *root) -> bool
  { return root && root->OnMouseMove(event); };
  bool handled = false;
  if (IsOpen(OverlayId::Palette))
  {
    handled |= routeMove(GetPlayerWindowRoot());
  }
  if (IsOpen(OverlayId::WorldGen) && WorldGenScreen)
  {
    handled |= routeMove(WorldGenScreen->GetRoot());
  }
  if (IsOpen(OverlayId::CharacterSheet) && CharacterSheetScreen)
  {
    handled |= routeMove(GetPlayerWindowRoot());
  }
  if (IsOpen(OverlayId::Crafting) && CraftingScreen)
  {
    handled |= routeMove(CraftingScreen->GetRoot());
  }
  if (IsOpen(OverlayId::Anvil) && AnvilScreen)
  {
    handled |= routeMove(AnvilScreen->GetRoot());
  }
  if (IsOpen(OverlayId::Chest) && ChestScreen)
  {
    handled |= routeMove(ChestScreen->GetRoot());
  }
  if (IsOpen(OverlayId::NpcInteraction) && NpcInteractionScreen)
  {
    handled |= routeMove(NpcInteractionScreen->GetRoot());
  }
  handled |= routeMove(HudScreen ? HudScreen->GetRoot() : nullptr);
  return handled;
}

void UOverlayManager::RouteCapturedUpFallback(const GuiMouseEvent &event,
                                              int pointerIndex)
{
  auto routeUp = [&](UGuiWidget *root)
  {
    if (root)
    {
      root->OnMouseUp(event);
    }
  };
  switch (PointerCaptures[pointerIndex])
  {
  case OverlayPointerCapture::Palette:
    if (IsOpen(OverlayId::Palette) && PaletteScreen)
    {
      routeUp(GetPlayerWindowRoot());
    }
    break;
  case OverlayPointerCapture::Crafting:
    if (IsOpen(OverlayId::Crafting) && CraftingScreen)
    {
      routeUp(CraftingScreen->GetRoot());
    }
    break;
  case OverlayPointerCapture::Anvil:
    if (IsOpen(OverlayId::Anvil) && AnvilScreen)
    {
      routeUp(AnvilScreen->GetRoot());
    }
    break;
  case OverlayPointerCapture::Chest:
    if (IsOpen(OverlayId::Chest) && ChestScreen)
    {
      routeUp(ChestScreen->GetRoot());
    }
    break;
  case OverlayPointerCapture::NpcInteraction:
    if (IsOpen(OverlayId::NpcInteraction) && NpcInteractionScreen)
    {
      routeUp(NpcInteractionScreen->GetRoot());
    }
    break;
  case OverlayPointerCapture::Death:
    if (IsOpen(OverlayId::Death) && DeathScreen)
    {
      routeUp(DeathScreen->GetRoot());
    }
    break;
  case OverlayPointerCapture::CharacterSheet:
    if (IsOpen(OverlayId::CharacterSheet) && CharacterSheetScreen)
    {
      routeUp(GetPlayerWindowRoot());
    }
    break;
  case OverlayPointerCapture::WorldGen:
    if (IsOpen(OverlayId::WorldGen) && WorldGenScreen)
    {
      routeUp(WorldGenScreen->GetRoot());
    }
    break;
  case OverlayPointerCapture::Console:
    if (IsOpen(OverlayId::Console) && ConsoleScreen)
    {
      routeUp(ConsoleScreen->GetRoot());
    }
    break;
  case OverlayPointerCapture::Hud:
    routeUp(HudScreen ? HudScreen->GetRoot() : nullptr);
#if defined(__ANDROID__)
    if (HudScreen)
    {
      HudScreen->ReleaseJoystickCaptureForPointer(event.PointerId);
    }
#endif
    break;
  case OverlayPointerCapture::None:
    break;
  }
}

bool UOverlayManager::RouteScroll(const GuiScrollEvent &event, int mouseX,
                                  int mouseY)
{
  auto routeScroll = [&](UGuiWidget *root) -> bool
  { return root && root->ScrollAtPoint(mouseX, mouseY, event); };
  if (IsOpen(OverlayId::CharacterSheet))
  {
    routeScroll(CharacterSheetScreen ? GetPlayerWindowRoot() : nullptr);
    return true;
  }
  if (IsOpen(OverlayId::Crafting))
  {
    routeScroll(CraftingScreen ? CraftingScreen->GetRoot() : nullptr);
    return true;
  }
  if (IsOpen(OverlayId::Anvil))
  {
    return true;
  }
  if (IsOpen(OverlayId::Chest))
  {
    return true;
  }
  if (IsOpen(OverlayId::NpcInteraction))
  {
    return true;
  }
  if (IsOpen(OverlayId::WorldGen) &&
      routeScroll(WorldGenScreen ? WorldGenScreen->GetRoot() : nullptr))
  {
    return true;
  }
  if (IsOpen(OverlayId::Palette) &&
      routeScroll(PaletteScreen ? GetPlayerWindowRoot() : nullptr))
  {
    return true;
  }
  if (IsOpen(OverlayId::Console) &&
      routeScroll(ConsoleScreen ? ConsoleScreen->GetRoot() : nullptr))
  {
    return true;
  }
  return routeScroll(HudScreen ? HudScreen->GetRoot() : nullptr);
}

void UOverlayManager::SyncPointerPressedAfterRelease(bool wasCrafting,
                                                     bool wasWorldGen)
{
  if (CraftingScreen && wasCrafting)
  {
    CraftingScreen->SetPointerPressed(
        std::find(PointerCaptures.begin(), PointerCaptures.end(),
                  OverlayPointerCapture::Crafting) != PointerCaptures.end());
  }
  if (WorldGenScreen && wasWorldGen)
  {
    WorldGenScreen->SetPointerPressed(
        std::find(PointerCaptures.begin(), PointerCaptures.end(),
                  OverlayPointerCapture::WorldGen) != PointerCaptures.end());
  }
}

void UOverlayManager::SetCraftingScreen(std::unique_ptr<UCraftingScreen> screen)
{
  CraftingScreen = std::move(screen);
}

void UOverlayManager::SetAnvilScreen(std::unique_ptr<UAnvilScreen> screen)
{
  AnvilScreen = std::move(screen);
}

void UOverlayManager::SetWorldGenScreen(
    std::unique_ptr<UWorldGenPaletteScreen> screen)
{
  WorldGenScreen = std::move(screen);
}

void UOverlayManager::ResetDeathScreen() { DeathScreen.reset(); }

void UOverlayManager::ResetWorldGenScreen() { WorldGenScreen.reset(); }

} // namespace cutum
