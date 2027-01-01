#include "Render/Engine/GeometryEngine.h"
#include "App/Application.h"

#include "App/ApplicationActionLifetime.h"
#include "App/Core.h"
#include "App/Platform/SaveFolderChooser.h"
#include "App/StoredApplicationActions.h"
#include "App/WorldOperationRunner.h"
#include "Core/Platform/Log.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Screens/WorldProgressScreen.h"
#include "World/Core/World.h"
#include "World/Persistence/SaveFailurePolicy.h"

#include <chrono>
#include <optional>
#include <string>

namespace cutum
{

namespace
{

WorldOperationKind OperationKindForRunnerOp(WorldRunnerOp op)
{
  switch (op)
  {
  case WorldRunnerOp::Save:
  case WorldRunnerOp::SaveThenLoad:
  case WorldRunnerOp::SaveThenCreate:
  case WorldRunnerOp::Relocate:
    return WorldOperationKind::Save;
  case WorldRunnerOp::Create:
    return WorldOperationKind::Create;
  case WorldRunnerOp::EnterGame:
    return WorldOperationKind::EnterGame;
  case WorldRunnerOp::Shutdown:
    return WorldOperationKind::Shutdown;
  case WorldRunnerOp::Load:
  default:
    return WorldOperationKind::Load;
  }
}

} // namespace

void UApplication::BeginShutdownOperation(const bool saveSession,
                                          const bool closeAfter)
{
  if (State == AppState::Loading)
  {
    return;
  }
  if (!Core || !World)
  {
    RequestQuit();
    return;
  }
  ShutdownCloseAfter = closeAfter;
  WorldRunnerRequest request;
  request.op = WorldRunnerOp::Shutdown;
  request.shutdownSaveSession = saveSession;
  request.shutdownCloseApplication = closeAfter;
  request.saveConfigAfter = false;
  BeginWorldOperation(std::move(request),
                      ApplicationShutdownCompleteAction{this});
}

bool UApplication::TryBeginShutdownFromWindowClose()
{
  if (!Core || !World)
  {
    return false;
  }
  if (State == AppState::Loading)
  {
    return true;
  }
  BeginShutdownOperation(HasWorldSession(), true);
  ShutdownFromWindowClose = true;
  return true;
}

bool UApplication::DidCompleteWindowClose() const
{
  return ShutdownFromWindowClose && QuitRequested && WorldOpRunner &&
         WorldOpRunner->ShouldCloseApplication();
}

bool UApplication::IsLoadFailureVisible() const
{
  return State == AppState::MainMenu && ProgressScreen && GuiContext &&
         GuiContext->GetScreen() == ProgressScreen && WorldOpRunner &&
         !WorldOpRunner->Succeeded() && !WorldOpRunner->HasSaveFailure() &&
         !WorldOpRunner->ErrorMessage().empty();
}

void UApplication::ShowWorldProgressScreen()
{
  if (PendingMenuAction.target<ApplicationQuarantineTerrainAction>())
  {
    PendingMenuAction = nullptr;
  }
  MainMenuScreen = nullptr;
  Overlays.CloseWorldMenuOverlays();
  FreeCursor = true;
  auto screen = std::make_unique<UWorldProgressScreen>();
  auto *progress = screen.get();
  ProgressScreen = nullptr;
  GuiContext->SetScreen(std::move(screen));
  ProgressScreen = progress;
  SyncCursorVisibility();
}

void UApplication::BeginWorldOperation(WorldRunnerRequest request,
                                       std::function<void()> onComplete)
{
  WarmupCoordinator.ResetFirstPaintBarrier();
  if (!Core || !World)
  {
    return;
  }
  ShutdownFromWindowClose = false;
  WorldOpOnComplete = std::move(onComplete);
  if (!WorldOpRunner)
  {
    WorldOpRunner = std::make_unique<UWorldOperationRunner>(*Core, *World);
  }
  State = AppState::Loading;
  ShowWorldProgressScreen();
  ProgressSink.Begin(OperationKindForRunnerOp(request.op));
  ProgressSink.Report("init", 0.f, "Starting...");
  if (ProgressScreen)
  {
    ProgressScreen->ApplySnapshot(ProgressSink.Get());
  }
  if (request.op == WorldRunnerOp::EnterGame)
  {
    World->SetEnterSessionPhase(EnterSessionPhase::CooperativeLoad);
  }
  request.retryTransientSave = true;
  WorldOpRunner->Start(std::move(request));
}

void UApplication::ShowFatalSaveFailure(const std::string &message)
{
  WorldOpOnComplete = nullptr;
  State = AppState::MainMenu;
  ShowWorldProgressScreen();
  ProgressSink.Begin(WorldOperationKind::Save);
  ProgressSink.End(false, message);
  InstallSaveRecoveryActions();
  SyncCursorVisibility();
}

void UApplication::InstallSaveRecoveryActions()
{
  if (!ProgressScreen)
  {
    return;
  }
  std::function<void()> choose;
  std::function<void()> quarantine;
  if (WorldSessionActive && World &&
      World->IsCooperativeSaveBlockedByUnreadableTerrain())
  {
    if (WorldOpRunner && WorldOpRunner->HasSaveFailure() &&
        ProgressSink.Get().errorMessage == World->GetCooperativeSaveError())
    {
      quarantine = ApplicationScheduleQuarantineTerrainAction{this};
    }
  }
#ifdef _WIN32
  else if (WorldSessionActive)
  {
    choose = ApplicationScheduleChooseSaveFolderAction{this};
  }
#endif
  ProgressScreen->SetFailureActions(
      ApplicationScheduleRetrySaveAction{this},
      ApplicationScheduleShowMenuAction{this}, std::move(choose),
      std::move(quarantine));
  ProgressScreen->ApplySnapshot(ProgressSink.Get());
}

void UApplication::QuarantineUnreadableTerrainAndSave()
{
  if (!World || !WorldSessionActive || State != AppState::MainMenu ||
      !ProgressScreen || GuiContext->GetScreen() != ProgressScreen || !Core ||
      !WorldOpRunner || !WorldOpRunner->HasSaveFailure() ||
      !World->IsCooperativeSaveBlockedByUnreadableTerrain() ||
      ProgressSink.Get().errorMessage != World->GetCooperativeSaveError() ||
      Core->GetActiveWorldFolder().string() != World->GetWorldFolderPath())
  {
    return;
  }
  std::string folder;
  std::string error;
  const size_t columns =
      World->QuarantineUnreadableTerrainColumns(&folder, &error);
  if (!columns)
  {
    CubatariumLogError("Save",
                       "Could not quarantine unreadable terrain: " + error);
    ShowFatalSaveFailure(
        "The damaged area could not be moved to the quarantine folder. "
        "Your latest changes remain in memory.");
    return;
  }
  CubatariumLogInfo("Save", "Quarantined " + std::to_string(columns) +
                                " unreadable terrain column(s) into " + folder);
  WorldRunnerRequest retry;
  retry.op = WorldRunnerOp::Save;
  retry.saveConfigAfter = false;
  BeginWorldOperation(std::move(retry));
}

void UApplication::ChooseSaveFolder()
{
#ifdef _WIN32
  if (!WorldSessionActive || State != AppState::MainMenu || !ProgressScreen ||
      GuiContext->GetScreen() != ProgressScreen)
  {
    return;
  }
  std::optional<std::filesystem::path> selected;
  try
  {
    selected = SaveFolderProbeChoice ? *SaveFolderProbeChoice
                                     : ChooseDesktopSaveFolder(Window);
  }
  catch (const std::exception &error)
  {
    CubatariumLogError("SaveFolder", error.what());
    ShowFatalSaveFailure(
        "The folder chooser could not be opened. Try choosing a save folder "
        "again.");
    return;
  }
  if (selected)
  {
    WorldRunnerRequest request;
    request.op = WorldRunnerOp::Relocate;
    request.relocationParent = std::move(*selected);
    request.saveConfigAfter = false;
    BeginWorldOperation(std::move(request));
  }
#endif
}

void UApplication::TickWorldMetadataSave(
    std::chrono::steady_clock::time_point now)
{
  if (!World || State == AppState::Loading || ProgressScreen)
  {
    return;
  }
  const auto error = World->TickWorldMetadataSave(now);
  if (SaveFailureNeedsNewLocation(error))
  {
    World->SuspendWorldMetadataSave();
    ShowFatalSaveFailure(
        error == std::errc::no_space_on_device
            ? "The save disk is full. Your latest changes remain in memory."
            : "The current save location cannot store this world. Your latest "
              "changes remain in memory.");
  }
}

void UApplication::OnWorldOperationFinished()
{
  const bool success = WorldOpRunner && WorldOpRunner->Succeeded();
  if (WorldOpRunner && WorldOpRunner->HasSaveFailure())
  {
    if (World)
    {
      World->ResumeAfterSessionSave();
    }
    WorldOpOnComplete = nullptr;
    State = AppState::MainMenu;
    FreeCursor = true;
    if (ProgressScreen)
    {
      InstallSaveRecoveryActions();
    }
    else
    {
      ShowMainMenu();
    }
    return;
  }
  if (WorldOpRunner && WorldOpRunner->IsShutdownOperation())
  {
    if (success && WorldOpOnComplete)
    {
      DispatchApplicationAction(WorldOpOnComplete, *this);
    }
    else if (!success && WorldOpRunner->ShouldCloseApplication())
    {
      RequestQuit();
    }
    return;
  }
  if (!success)
  {
    if (World)
    {
      World->SetEnterSessionPhase(EnterSessionPhase::None);
    }
    if (WorldOpRunner && WorldOpRunner->FailedAfterLoadSwitch())
    {
      WorldSessionActive = false;
      if (World)
      {
        World->SuspendWorldMetadataSave();
      }
    }
    State = AppState::MainMenu;
    WorldOpOnComplete = nullptr;
    if (ProgressScreen && WorldOpRunner &&
        !WorldOpRunner->ErrorMessage().empty())
    {
      ProgressSink.Begin(WorldOperationKind::Load);
      ProgressSink.End(false, WorldOpRunner->ErrorMessage());
      ProgressScreen->SetFailureActions(
          {}, ApplicationScheduleShowMenuAction{this});
      ProgressScreen->ApplySnapshot(ProgressSink.Get());
      FreeCursor = true;
      SyncCursorVisibility();
    }
    else
    {
      ShowMainMenu();
    }
    return;
  }

  if (WorldOpRunner && WorldOpRunner->ShouldEnterGame())
  {
    World->PrepareEnterGameSession();
    if (World->ConsumeOwnershipRecoveryNotice())
    {
      ShowInteractionMessage(
          "Recovered a saved generation or detached an invalid group. "
          "To undo, close the game and restore originals from "
          "ownership-backups in this world folder.",
          15.f);
    }
    if (ProgressSink.Get().kind != WorldOperationKind::EnterGame)
    {
      ProgressSink.Begin(WorldOperationKind::EnterGame);
      ProgressSink.Report("prepare_view", 0.0f, "Entering world...");
      if (ProgressScreen)
      {
        ProgressScreen->ApplySnapshot(ProgressSink.Get());
      }
    }
    WarmupCoordinator.ArmFirstPaintBarrier(*World);
  }
  else if (WorldOpOnComplete)
  {
    DispatchApplicationAction(WorldOpOnComplete, *this);
  }
  else
  {
    ShowMainMenu();
    State = AppState::MainMenu;
  }
}

AppSettingsSnapshot UApplication::LoadAppSettingsSnapshot() const
{
  return Core ? Core->GetAppSettings() : AppSettingsSnapshot{};
}

ProceduralSettings UApplication::LoadProceduralTemplate() const
{
  return Core ? Core->GetProceduralTemplate() : ProceduralSettings{};
}

void UApplication::SaveAppAndTemplateSettings(
    const AppSettingsSnapshot &app, const ProceduralSettings &procedural)
{
  if (!Core)
  {
    return;
  }
  Core->ApplyAppSettings(app);
  Core->SetProceduralTemplate(procedural);
  Core->SaveConfigFile();
  Ui = Core->GetUiSettings();
  if (GuiContext)
  {
    GuiContext->SetLanguage(Ui.Language);
  }
  UpdateUiScale(LastFramebufferWidth, LastFramebufferHeight,
                LastPlatformMetrics);
  if (Geometry)
  {
    Geometry->SetShowHud(Ui.LegacyHud);
    Geometry->SetShowPerformance(Ui.ShowPerformance);
  }
  if (World)
  {
    if (auto user = World->GetCurrentUser())
    {
      World->EnsurePlayerHotbarCount(user, static_cast<size_t>(Ui.HotbarCount));
    }
  }
  SyncCursorVisibility();
}

void UApplication::CreateNewWorld(const NewWorldRequest &newWorld)
{
  if (!Core)
  {
    return;
  }
  WorldRunnerRequest request;
  request.op = WorldSessionActive && World && !World->GetWorldName().empty()
                   ? WorldRunnerOp::SaveThenCreate
                   : WorldRunnerOp::Create;
  request.settings = newWorld.Settings;
  request.packs = newWorld.Selection;
  request.view = newWorld.View;
  request.gameMode = newWorld.GameMode;
  request.difficulty = newWorld.Difficulty;
  request.allowCheats = newWorld.AllowCheats;
  request.enterGameAfter = true;
  request.saveConfigAfter = true;
  BeginWorldOperation(std::move(request));
}

std::vector<InstalledPackInfo> UApplication::ListInstalledResourcePacks() const
{
  return Core ? Core->ListInstalledResourcePacks()
              : std::vector<InstalledPackInfo>{};
}

std::vector<std::string> UApplication::GetDefaultEnabledResourcePacks() const
{
  return Core ? Core->GetDefaultEnabledResourcePacks()
              : std::vector<std::string>{};
}

ResourcePackSelection UApplication::GetDefaultResourcePackSelection() const
{
  return Core ? Core->GetDefaultResourcePackSelection()
              : ResourcePackSelection{};
}

std::vector<std::string>
UApplication::PeekWorldResourcePacks(const std::string &worldName) const
{
  return Core ? Core->PeekWorldResourcePacks(worldName)
              : std::vector<std::string>{};
}

ResourcePackSelection UApplication::GetCurrentWorldResourcePackSelection() const
{
  return Core ? Core->GetCurrentWorldResourcePackSelection()
              : ResourcePackSelection{};
}

bool UApplication::ApplyResourcePacksToCurrentWorld(
    const ResourcePackSelection &selection)
{
  if (!Core || !World)
  {
    return false;
  }
  if (!Core->ApplyResourcePacksInMemory(selection))
  {
    return false;
  }
  RefreshBlockCatalog();
  return World->RequestWorldMetadataSave();
}

ThrowSettings UApplication::GetCurrentThrowSettings() const
{
  return World ? World->GetThrowSettings() : ThrowSettings{};
}

bool UApplication::ApplyThrowSettings(const ThrowSettings &settings)
{
  if (!World)
  {
    return false;
  }
  World->SetThrowSettings(settings);
  return World->RequestWorldMetadataSave();
}

WorldViewSettings UApplication::GetCurrentWorldViewSettings() const
{
  return Core ? Core->GetCurrentWorldViewSettings() : WorldViewSettings{};
}

bool UApplication::ApplyViewSettingsToCurrentWorld(
    const WorldViewSettings &view)
{
  if (!Core || !World)
  {
    return false;
  }
  const bool ok = Core->ApplyViewSettingsInMemory(view);
  if (ok)
  {
    OnGameplayViewProjectionChanged();
  }
  return ok && World->RequestWorldMetadataSave();
}

bool UApplication::ApplyWorldSettings(const ResourcePackSelection &selection,
                                      const WorldViewSettings &view)
{
  if (!Core || !World)
  {
    return false;
  }
  const bool packsChanged = [&]
  {
    const auto current = Core->GetCurrentWorldResourcePackSelection();
    const auto &owner =
        selection.WorldgenOwner.empty() && !selection.Primary.empty()
            ? selection.Primary.front()
            : selection.WorldgenOwner;
    return selection.Primary != current.Primary ||
           selection.Secondary != current.Secondary ||
           owner != current.WorldgenOwner;
  }();
  if (packsChanged)
  {
    if (!Core->ApplyResourcePacksInMemory(selection))
    {
      return false;
    }
    RefreshBlockCatalog();
  }
  if (!Core->ApplyViewSettingsInMemory(view))
  {
    return false;
  }
  OnGameplayViewProjectionChanged();
  return World->RequestWorldMetadataSave();
}

void UApplication::LoadSelectedWorld(const std::string &worldName)
{
  if (!Core)
  {
    return;
  }
  WorldRunnerRequest request;
  request.op = WorldSessionActive && World && !World->GetWorldName().empty()
                   ? WorldRunnerOp::SaveThenLoad
                   : WorldRunnerOp::Load;
  request.worldName = worldName;
  request.enterGameAfter = true;
  request.saveConfigAfter = true;
  BeginWorldOperation(std::move(request));
}

void UApplication::RefreshWorldList()
{
  if (Core)
  {
    Core->RefreshWorldList();
  }
}

const std::vector<std::string> &UApplication::GetWorldNames() const
{
  static const std::vector<std::string> kEmpty;
  return Core ? Core->GetWorldList() : kEmpty;
}

} // namespace cutum
