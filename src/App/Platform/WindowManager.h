#ifndef WINDOWMANAGER_H
#define WINDOWMANAGER_H

#define GLFW_INCLUDE_NONE
#include "App/FrameLoopCoordinator.h"
#include "App/Platform/FlightCaptureReceipt.h"
#include "App/Platform/InputManager.h"
#include "App/Platform/WindowFlightDiagnostics.h"
#include "Gpu/GlIncludes.h"
#include "Render/Engine/TextRenderer.h"
#include <GLFW/glfw3.h>
#include <chrono>
#include <filesystem>
#include <functional>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <memory>
#include <optional>
#include <unordered_map>

namespace cutum
{

class UCore;
class UWorld;
class UGeometryEngine;
class UViewEngine;
class UInputManager;
class UApplication;
class UDesktopPlatformWindow;
class UBlockInputController;
struct FlightCaptureGpuCheckpoint;
struct FlightCaptureCpuStorage;
struct DesktopShutdownCheckpoint;
struct PngAllocationObserver;

class UWindowManager
{
public:
  UWindowManager();
  ~UWindowManager();

  bool Initialize(int width = 1280, int height = 720,
                  const char *title = "Cubatarium", bool visible = true);
  void Run(FlightCaptureGpuCheckpoint *captureCheckpoint = nullptr);
  void InspectFlightCaptureGpuBuffers(class TerrainGpuBufferCensus &out) const;
  void SetStopPredicate(std::function<bool()> predicate);
  /// Synthetic held keys for headless autopilot (OR'd with real keyboard).
  void SetAutopilotKey(KeyCode key, bool held);
  void ClearAutopilotKeys();
  /// Main render thread: nonblocking readback pump and bounded admission.
  bool IsDiagnosticCaptureReady();
  /// Queue a pose capture for the next rendered frame.
  bool RequestDiagnosticCapture(unsigned id)
  {
    return FlightDiagnostics.RequestDiagnosticCapture(id);
  }
  unsigned GetDiagnosticCapturesQueued() const
  {
    return FlightDiagnostics.GetDiagnosticCapturesQueued();
  }
  /// Flight-sim / harness: skip budgeted autosave (avoids multi-second hitch).
  void SetAutosaveEnabled(bool enabled)
  {
    FrameLoop.SetAutosaveEnabled(enabled);
  }
  UAutosaveController &GetAutosaveController()
  {
    return FrameLoop.GetAutosave();
  }
  const UAutosaveController &GetAutosaveController() const
  {
    return FrameLoop.GetAutosave();
  }
  void Shutdown(DesktopShutdownCheckpoint *checkpoint = nullptr);

  void SetInstances(std::shared_ptr<UCore> core, std::shared_ptr<UWorld> world,
                    std::shared_ptr<UGeometryEngine> geometries,
                    std::shared_ptr<UViewEngine> views);
  void SetApplication(std::shared_ptr<UApplication> application);
  void SetTextRenderer(std::shared_ptr<UTextRenderer> text_renderer);

  void SetWindowSize(int width, int height);
  void SetFullscreen(bool fullscreen);
  bool ShouldClose() const;

  int GetWidth() const { return WindowWidth; }
  int GetHeight() const { return WindowHeight; }

  GLFWwindow *GetWindow() const { return Window; }

  /// Reset RMB camera baseline (e.g. on Esc -> menu).
  void ResetGameplayMouseCapture();
  /// Reset LMB/RMB place-break state after projection change.
  void CancelGameplayPointerInteraction();

  void SetSkyColor(float r, float g, float b, float a = 1.0f);
  void SetSkyColor(const glm::vec4 &color);
  glm::vec4 GetSkyColor() const;
  void SetGradientSky(bool useGradient);
  bool IsGradientSky() const;

  /// Apply VSync / present settings from Core render config (after Startup).
  void ApplyPresentSettings();

private:
  FrameLoopContext MakeFrameLoopContext() const;
  static void ErrorCallback(int error, const char *description);
  static void WindowCloseCallback(GLFWwindow *window);

  void ProcessInput();
  void Render();
  void SetupCallbacks();
  void InitializeOpenGL();

  void HandleKeyEvent(KeyCode key, KeyState state, int Mods);
  void HandleMouseButtonEvent(MouseButton Button, bool Pressed, glm::vec2 pos);
  void HandleMouseMoveEvent(glm::vec2 pos, glm::vec2 delta);
  void HandleWindowResizeEvent(int width, int height);

private: // Instances of core systems
  std::shared_ptr<UCore> Core;
  std::shared_ptr<UGeometryEngine> Geometries;
  std::shared_ptr<UViewEngine> Views;
  std::shared_ptr<UWorld> World;
  std::shared_ptr<UInputManager> InputManager;
  std::shared_ptr<UTextRenderer> TextRenderer;
  std::shared_ptr<UApplication> Application;

  std::unique_ptr<UBlockInputController> BlockInput;
  UFrameLoopCoordinator FrameLoop;
  UWindowFlightDiagnostics FlightDiagnostics;

  friend struct WindowCaptureGpuStorageProbe;
  friend void RunSaveErrorUiProbe(UApplication &application, UCore &core,
                                  UDesktopPlatformWindow &desktop);

  void SetFlightCaptureMemoryProbe(PngAllocationObserver observer);
  FlightCaptureCpuStorage InspectFlightCaptureCpuStorage() const;
  bool QueueFlightCapture(
      const std::filesystem::path &path, uint32_t index, float cameraX,
      float cameraY, GLenum source,
      std::optional<FlightCaptureReceipt> receipt = std::nullopt);
  void StopFlightCapture(FlightCaptureGpuCheckpoint *checkpoint = nullptr);

private: // Window and rendering state
  GLFWwindow *Window;

  int WindowWidth;
  int WindowHeight;
  float ContentScaleX{1.0f};
  float ContentScaleY{1.0f};
  bool UiMetricsDirty{true};

  bool IsRunning;
  bool IsInitialized;

  std::chrono::high_resolution_clock::time_point LastFrameTime;
  double DeltaTime;

  glm::vec4 SkyColor;
  bool UseGradientSky;
  std::function<bool()> StopPredicate;
  std::unordered_map<int, bool> AutopilotKeys;
};

} // namespace cutum

#endif // WINDOWMANAGER_H
