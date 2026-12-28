#include "App/AutosaveController.h"
#include "World/Persistence/SaveFailurePolicy.h"

#include <chrono>
#include <iostream>
#include <string>
#include <system_error>
#include <vector>

namespace
{

using cutum::AutosaveStepOutcome;
using cutum::IUAutosaveHost;
using cutum::kSaveRetryDelay;
using cutum::UAutosaveController;

int Failures = 0;

void Check(bool condition, const char *message)
{
  if (!condition)
  {
    std::cerr << "FAIL: " << message << "\n";
    ++Failures;
  }
}

class UFakeAutosaveHost final : public IUAutosaveHost
{
public:
  bool InGame{true};
  bool MainMenuWithSession{false};
  bool OwnershipWritable{true};
  std::string WorldFolder{"worlds/TestWorld"};
  bool FrameEditHot{false};
  bool ActiveCoopOp{false};
  int StepsRemaining{0};
  AutosaveStepOutcome FinalOutcome{};

  int DeferredCount{0};
  int SkippedTickCount{0};
  int CancelCount{0};
  int BeginCount{0};
  int StepCount{0};
  std::vector<std::string> FatalMessages;

  bool IsInGame() const override { return InGame; }
  bool IsMainMenuWithWorldSession() const override
  {
    return MainMenuWithSession;
  }
  bool CanWriteOwnership() const override { return OwnershipWritable; }
  std::string GetActiveWorldFolder() const override { return WorldFolder; }
  bool IsFrameEditHot() const override { return FrameEditHot; }
  void RecordAutosaveDeferred() override { ++DeferredCount; }
  void RecordAutosaveSkippedTick() override { ++SkippedTickCount; }
  bool HasActiveCooperativeOperation() const override { return ActiveCoopOp; }
  void CancelCooperativeOperation() override
  {
    ++CancelCount;
    ActiveCoopOp = false;
  }
  void BeginCooperativeSave(const std::string &) override
  {
    ++BeginCount;
    ActiveCoopOp = true;
  }
  AutosaveStepOutcome TickCooperativeSaveStep() override
  {
    ++StepCount;
    if (StepsRemaining > 1)
    {
      --StepsRemaining;
      return AutosaveStepOutcome{false, {}, {}, false};
    }
    StepsRemaining = 0;
    ActiveCoopOp = false;
    AutosaveStepOutcome out = FinalOutcome;
    out.Finished = true;
    return out;
  }
  void ShowFatalSaveFailure(const std::string &message) override
  {
    FatalMessages.push_back(message);
  }
};

std::chrono::steady_clock::duration Seconds(double sec)
{
  return std::chrono::duration_cast<std::chrono::steady_clock::duration>(
      std::chrono::duration<double>(sec));
}

void TestFirstInGameFrameArmsWithoutFiring()
{
  UAutosaveController autosave;
  UFakeAutosaveHost host;
  const auto t0 = std::chrono::steady_clock::now();

  autosave.TickTimer(host, t0 + Seconds(500.0));
  Check(autosave.HasSeenInGame(), "first InGame frame marks seen");
  Check(!autosave.IsRequested(), "first InGame frame does not fire autosave");

  autosave.TickTimer(
      host,
      t0 + Seconds(500.0 + UAutosaveController::KAutosaveIntervalSec - 0.05));
  Check(!autosave.IsRequested(), "timer waits full 180s interval");

  autosave.TickTimer(
      host, t0 + Seconds(500.0 + UAutosaveController::KAutosaveIntervalSec));
  Check(autosave.IsRequested(), "timer requests autosave at 180s");
}

void TestEditHotDefersBeginAndSkipsInFlightTicks()
{
  UAutosaveController autosave;
  UFakeAutosaveHost host;
  const auto t0 = std::chrono::steady_clock::now();

  autosave.TickTimer(host, t0);
  const auto tDue = t0 + Seconds(UAutosaveController::KAutosaveIntervalSec);
  autosave.TickTimer(host, tDue);
  Check(autosave.IsRequested(), "autosave requested");

  host.FrameEditHot = true;
  autosave.RefreshEditHotSticky(host, tDue);
  autosave.TickBudgetedSave(host, tDue);
  Check(host.DeferredCount == 1 && host.BeginCount == 0 &&
            autosave.IsRequested() && !autosave.IsInProgress(),
        "edit-hot frame defers BeginCooperativeSave");

  host.FrameEditHot = false;
  autosave.TickBudgetedSave(host, tDue + Seconds(1.0));
  Check(host.DeferredCount == 2 && host.BeginCount == 0,
        "1.5s sticky window continues deferring BeginCooperativeSave");

  host.StepsRemaining = 2;
  const auto tAfterSticky =
      tDue + Seconds(UAutosaveController::KEditHotStickySec + 0.01);
  autosave.TickBudgetedSave(host, tAfterSticky);
  Check(host.BeginCount == 1 && host.StepCount == 1 && autosave.IsInProgress(),
        "autosave begins and runs 1st budgeted chunk after sticky window");

  host.FrameEditHot = true;
  autosave.RefreshEditHotSticky(host, tAfterSticky + Seconds(0.1));
  autosave.TickBudgetedSave(host, tAfterSticky + Seconds(0.1));
  Check(host.SkippedTickCount == 1 && host.StepCount == 1 &&
            autosave.IsInProgress(),
        "edit-hot skips budgeted tick while save is in flight");

  host.FrameEditHot = false;
  autosave.TickBudgetedSave(
      host,
      tAfterSticky + Seconds(0.1 + UAutosaveController::KEditHotStickySec + 0.05));
  Check(!autosave.IsInProgress() && !autosave.IsRequested() &&
            host.StepCount == 2,
        "save finishes cleanly after sticky cools down");
}

void TestExitToMenuCancelsInFlightAndStartsFreshSessionSave()
{
  UAutosaveController autosave;
  UFakeAutosaveHost host;
  const auto t0 = std::chrono::steady_clock::now();

  autosave.TickTimer(host, t0);
  const auto tDue = t0 + Seconds(UAutosaveController::KAutosaveIntervalSec);
  autosave.TickTimer(host, tDue);
  host.StepsRemaining = 3;
  autosave.TickBudgetedSave(host, tDue);
  Check(autosave.IsInProgress(), "in-game autosave in progress");

  host.InGame = false;
  host.MainMenuWithSession = true;
  autosave.TickTimer(host, tDue + Seconds(1.0));
  Check(host.CancelCount == 1 && !autosave.IsInProgress() &&
            autosave.IsRequested(),
        "leaving InGame to MainMenu cancels stale save and requests fresh one");

  host.StepsRemaining = 1;
  autosave.TickBudgetedSave(host, tDue + Seconds(1.0));
  Check(host.BeginCount == 2 && !autosave.IsInProgress() &&
            !autosave.IsRequested(),
        "fresh menu autosave completes");
}

void TestTransientRetryAndFatalFailures()
{
  UAutosaveController autosave;
  UFakeAutosaveHost host;
  const auto t0 = std::chrono::steady_clock::now();

  autosave.TickTimer(host, t0);
  const auto tDue = t0 + Seconds(UAutosaveController::KAutosaveIntervalSec);
  autosave.TickTimer(host, tDue);

  host.StepsRemaining = 1;
  host.FinalOutcome.ErrorMessage = "transient sharing violation";
  host.FinalOutcome.ErrorCode =
      std::make_error_code(std::errc::resource_unavailable_try_again);
  autosave.TickBudgetedSave(host, tDue);
  Check(autosave.IsRequested() && !autosave.IsInProgress() &&
            host.FatalMessages.empty(),
        "transient failure schedules silent retry");

  autosave.TickBudgetedSave(host,
                            tDue + kSaveRetryDelay - std::chrono::milliseconds(1));
  Check(host.BeginCount == 1, "retry respects kSaveRetryDelay");

  host.FinalOutcome = {};
  autosave.TickBudgetedSave(host, tDue + kSaveRetryDelay);
  Check(host.BeginCount == 2 && !autosave.IsRequested() &&
            !autosave.IsInProgress(),
        "retry succeeds after kSaveRetryDelay");

  const auto tNext =
      tDue + kSaveRetryDelay + Seconds(UAutosaveController::KAutosaveIntervalSec);
  autosave.TickTimer(host, tNext);
  host.FinalOutcome.ErrorMessage = "disk full";
  host.FinalOutcome.ErrorCode =
      std::make_error_code(std::errc::no_space_on_device);
  autosave.TickBudgetedSave(host, tNext);
  Check(!autosave.IsRequested() && host.FatalMessages.size() == 1 &&
            host.FatalMessages[0].find("disk is full") != std::string::npos,
        "disk-full triggers fatal save failure UI");
}

} // namespace

int main()
{
  TestFirstInGameFrameArmsWithoutFiring();
  TestEditHotDefersBeginAndSkipsInFlightTicks();
  TestExitToMenuCancelsInFlightAndStartsFreshSessionSave();
  TestTransientRetryAndFatalFailures();
  if (Failures != 0)
  {
    std::cerr << "autosave_controller_test: " << Failures << " failure(s)\n";
    return 1;
  }
  std::cout << "autosave_controller_test: PASS\n";
  return 0;
}
