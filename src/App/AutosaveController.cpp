#include "App/AutosaveController.h"

#include "World/Persistence/SaveFailurePolicy.h"

namespace cutum
{

UAutosaveController::UAutosaveController()
    : LastAutosaveTime(std::chrono::steady_clock::now())
{
}

AutosaveStateSnapshot UAutosaveController::CaptureState() const noexcept
{
  AutosaveStateSnapshot snapshot;
  snapshot.Enabled = AutosaveEnabled;
  snapshot.Requested = AutosaveRequested;
  snapshot.InProgress = AutosaveInProgress;
  snapshot.SeenInGame = SeenInGameForAutosave;
  snapshot.LastAutosaveTime = LastAutosaveTime;
  snapshot.RetryAt = AutosaveRetryAt;
  snapshot.EditHotUntil = EditHotUntil;
  return snapshot;
}

void UAutosaveController::RestoreState(
    const AutosaveStateSnapshot &snapshot) noexcept
{
  AutosaveEnabled = snapshot.Enabled;
  AutosaveRequested = snapshot.Requested;
  AutosaveInProgress = snapshot.InProgress;
  SeenInGameForAutosave = snapshot.SeenInGame;
  LastAutosaveTime = snapshot.LastAutosaveTime;
  AutosaveRetryAt = snapshot.RetryAt;
  EditHotUntil = snapshot.EditHotUntil;
}

bool UAutosaveController::IsEditHot(
    const IUAutosaveHost &host,
    std::chrono::steady_clock::time_point now) const
{
  if (!host.IsInGame())
  {
    return false;
  }
  if (host.IsFrameEditHot())
  {
    return true;
  }
  return now < EditHotUntil;
}

void UAutosaveController::RefreshEditHotSticky(
    const IUAutosaveHost &host, std::chrono::steady_clock::time_point now)
{
  if (host.IsFrameEditHot())
  {
    EditHotUntil =
        now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                  std::chrono::duration<double>(KEditHotStickySec));
  }
}

void UAutosaveController::TickTimer(IUAutosaveHost &host,
                                    std::chrono::steady_clock::time_point now)
{
  if (host.IsInGame())
  {
    // Loading can exceed the interval; do not fire autosave on the first
    // InGame frame or the hitch starves streaming/flight for minutes.
    if (!SeenInGameForAutosave)
    {
      SeenInGameForAutosave = true;
      LastAutosaveTime = now;
    }
    else if (AutosaveEnabled && !AutosaveInProgress && !AutosaveRequested &&
             std::chrono::duration<double>(now - LastAutosaveTime).count() >=
                 KAutosaveIntervalSec)
    {
      // Do not advance LastAutosaveTime here — deferred Begin would burn the
      // interval (dig hitch manual 215711).
      AutosaveRequested = true;
    }
  }
  else
  {
    // Leaving the game for the menu: save the session there once. A save
    // begun before may have missed the last edits, start a fresh one.
    if (SeenInGameForAutosave && AutosaveEnabled &&
        host.IsMainMenuWithWorldSession())
    {
      if (AutosaveInProgress)
      {
        host.CancelCooperativeOperation();
      }
      AutosaveInProgress = false;
      AutosaveRequested = true;
      AutosaveRetryAt = {};
    }
    SeenInGameForAutosave = false;
  }
}

void UAutosaveController::TickBudgetedSave(
    IUAutosaveHost &host, std::chrono::steady_clock::time_point now)
{
  if (!AutosaveEnabled)
  {
    AutosaveRequested = false;
    AutosaveInProgress = false;
    AutosaveRetryAt = {};
    return;
  }
  const bool savesHere =
      host.IsInGame() || host.IsMainMenuWithWorldSession();
  if (!savesHere || !host.CanWriteOwnership())
  {
    if (AutosaveInProgress || AutosaveRequested)
    {
      AutosaveInProgress = false;
      AutosaveRequested = false;
      AutosaveRetryAt = {};
    }
    return;
  }
  if (AutosaveRequested && !AutosaveInProgress)
  {
    if (now < AutosaveRetryAt)
    {
      return;
    }
    if (IsEditHot(host, now))
    {
      host.RecordAutosaveDeferred();
      return;
    }
    const std::string folder = host.GetActiveWorldFolder();
    if (folder.empty() || host.HasActiveCooperativeOperation())
    {
      // Keep AutosaveRequested so we retry next frame.
      return;
    }
    host.BeginCooperativeSave(folder);
    AutosaveInProgress = true;
    AutosaveRequested = false;
    AutosaveRetryAt = {};
    LastAutosaveTime = now;
  }
  if (!AutosaveInProgress)
  {
    return;
  }
  if (!host.HasActiveCooperativeOperation())
  {
    AutosaveInProgress = false;
    return;
  }
  if (IsEditHot(host, now))
  {
    host.RecordAutosaveSkippedTick();
    return;
  }
  const AutosaveStepOutcome outcome = host.TickCooperativeSaveStep();
  if (!outcome.Finished)
  {
    return;
  }
  const bool failed = !outcome.ErrorMessage.empty();
  AutosaveInProgress = false;
  LastAutosaveTime = now;
  if (failed && outcome.ErrorCode == std::errc::invalid_argument)
  {
    // An ID-table conflict cannot be fixed by retrying the same write.
    host.ShowFatalSaveFailure(outcome.ErrorMessage);
  }
  else if (failed && SaveFailureNeedsNewLocation(outcome.ErrorCode))
  {
    const bool diskFull = outcome.ErrorCode == std::errc::no_space_on_device;
    host.ShowFatalSaveFailure(
        diskFull
            ? "The save disk is full. Your latest changes remain in memory."
            : "The current save location cannot store this world. Your latest "
              "changes remain in memory.");
  }
  else if (failed)
  {
    AutosaveRequested = true;
    // Unreadable terrain waits for the player's choice at the next explicit
    // save; retrying it every 250 ms would only repeat the 3 s wait.
    AutosaveRetryAt =
        now + (outcome.BlockedByUnreadableTerrain
                   ? std::chrono::duration_cast<
                         std::chrono::steady_clock::duration>(
                         std::chrono::duration<double>(KAutosaveIntervalSec))
                   : std::chrono::duration_cast<
                         std::chrono::steady_clock::duration>(kSaveRetryDelay));
  }
}

} // namespace cutum
