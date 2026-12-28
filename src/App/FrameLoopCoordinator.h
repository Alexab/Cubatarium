#ifndef FRAME_LOOP_COORDINATOR_H
#define FRAME_LOOP_COORDINATOR_H

#include "App/AutosaveController.h"

#include <functional>
#include <memory>

struct GLFWwindow;

namespace cutum
{

class UCore;
class UWorld;
class UGeometryEngine;
class UViewEngine;
class UApplication;
class UBlockInputController;

struct FrameLoopContext
{
  UCore *Core{nullptr};
  std::shared_ptr<UWorld> World;
  std::shared_ptr<UGeometryEngine> Geometries;
  UViewEngine *Views{nullptr};
  UApplication *Application{nullptr};
  UBlockInputController *BlockInput{nullptr};
  GLFWwindow *DesktopWindow{nullptr};
};

class UFrameLoopCoordinator
{
public:
  UAutosaveController &GetAutosave() { return Autosave; }
  const UAutosaveController &GetAutosave() const { return Autosave; }

  void SetAutosaveEnabled(bool enabled) { Autosave.SetEnabled(enabled); }
  bool IsAutosaveEnabled() const { return Autosave.IsEnabled(); }

  static void PrepareFrameDelta(UWorld *world, double deltaTime);

  void TickFrame(const FrameLoopContext &ctx, double deltaTime,
                 const std::function<void()> &processPlatformInput,
                 const std::function<void()> &preApplicationUpdate = {});

  void TickWorldLogic(const FrameLoopContext &ctx, double deltaTime);
  void TickBudgetedAutosave(const FrameLoopContext &ctx);

  static void RecordFrameTiming(const FrameLoopContext &ctx, double swapWaitMs,
                                double frameWallMs);

  static void RefreshEngineEditHotSticky(
      UAutosaveController &autosave, UWorld *world,
      std::chrono::steady_clock::time_point now =
          std::chrono::steady_clock::now());
  static void TickEngineAutosaveTimer(
      UAutosaveController &autosave, UCore *core, UWorld *world,
      UApplication *application,
      std::chrono::steady_clock::time_point now =
          std::chrono::steady_clock::now());
  static void TickEngineBudgetedAutosave(
      UAutosaveController &autosave, UCore *core, UWorld *world,
      UApplication *application,
      std::chrono::steady_clock::time_point now =
          std::chrono::steady_clock::now());

private:
  static void ResetPerFramePhysicsTelemetry(UWorld &world);
  static void ExecuteFlightSimBreakIfRequested(UWorld &world);
  static void ApplyDiagnosticBreakEyeOverride(UWorld &world);

  UAutosaveController Autosave;
};

} // namespace cutum

#endif // FRAME_LOOP_COORDINATOR_H
