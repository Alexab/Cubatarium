#ifndef AUTOSAVE_CONTROLLER_H
#define AUTOSAVE_CONTROLLER_H

#include <chrono>
#include <string>
#include <system_error>

namespace cutum
{

struct AutosaveStepOutcome
{
  bool Finished{false};
  std::string ErrorMessage;
  std::error_code ErrorCode;
  bool BlockedByUnreadableTerrain{false};
};

class IUAutosaveHost
{
public:
  virtual ~IUAutosaveHost() = default;

  virtual bool IsInGame() const = 0;
  virtual bool IsMainMenuWithWorldSession() const = 0;
  virtual bool CanWriteOwnership() const = 0;
  virtual std::string GetActiveWorldFolder() const = 0;
  virtual bool IsFrameEditHot() const = 0;
  virtual void RecordAutosaveDeferred() = 0;
  virtual void RecordAutosaveSkippedTick() = 0;
  virtual bool HasActiveCooperativeOperation() const = 0;
  virtual void CancelCooperativeOperation() = 0;
  virtual void BeginCooperativeSave(const std::string &folder) = 0;
  virtual AutosaveStepOutcome TickCooperativeSaveStep() = 0;
  virtual void ShowFatalSaveFailure(const std::string &message) = 0;
};

struct AutosaveStateSnapshot
{
  bool Enabled{true};
  bool Requested{false};
  bool InProgress{false};
  bool SeenInGame{false};
  std::chrono::steady_clock::time_point LastAutosaveTime{};
  std::chrono::steady_clock::time_point RetryAt{};
  std::chrono::steady_clock::time_point EditHotUntil{};
};

class UAutosaveController
{
public:
  static constexpr double KAutosaveIntervalSec = 180.0;
  static constexpr double KEditHotStickySec = 1.5;

  UAutosaveController();

  void SetEnabled(bool enabled) { AutosaveEnabled = enabled; }
  bool IsEnabled() const { return AutosaveEnabled; }
  bool IsRequested() const { return AutosaveRequested; }
  bool IsInProgress() const { return AutosaveInProgress; }
  bool HasSeenInGame() const { return SeenInGameForAutosave; }
  void ResetSeenInGame() { SeenInGameForAutosave = false; }
  void ClearEditHotUntil() { EditHotUntil = {}; }

  AutosaveStateSnapshot CaptureState() const noexcept;
  void RestoreState(const AutosaveStateSnapshot &snapshot) noexcept;

  bool IsEditHot(const IUAutosaveHost &host,
                 std::chrono::steady_clock::time_point now) const;
  void RefreshEditHotSticky(const IUAutosaveHost &host,
                            std::chrono::steady_clock::time_point now);
  void TickTimer(IUAutosaveHost &host,
                 std::chrono::steady_clock::time_point now);
  void TickBudgetedSave(IUAutosaveHost &host,
                        std::chrono::steady_clock::time_point now);

private:
  bool AutosaveEnabled{true};
  bool AutosaveRequested{false};
  bool AutosaveInProgress{false};
  bool SeenInGameForAutosave{false};
  std::chrono::steady_clock::time_point LastAutosaveTime{};
  std::chrono::steady_clock::time_point AutosaveRetryAt{};
  std::chrono::steady_clock::time_point EditHotUntil{};
};

} // namespace cutum

#endif // AUTOSAVE_CONTROLLER_H
