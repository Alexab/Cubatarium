#ifndef WINDOWMANAGER_H
#define WINDOWMANAGER_H

#define GLFW_INCLUDE_NONE
#include "App/Platform/InputManager.h"
#include "App/Platform/FlightCaptureReceipt.h"
#include "Render/Engine/TextRenderer.h"
#include "Render/GlIncludes.h"
#include <GLFW/glfw3.h>
#include <chrono>
#include <functional>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <memory>
#include <optional>
#include <filesystem>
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
class UFlightCaptureService;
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
    if (PendingDiagnosticCapture)
      return false;
    PendingDiagnosticCapture = id;
    return true;
  }
  unsigned GetDiagnosticCapturesQueued() const
  {
    return DiagnosticCapturesQueued;
  }
  /// Flight-sim / harness: skip budgeted autosave (avoids multi-second hitch).
  void SetAutosaveEnabled(bool enabled) { AutosaveEnabled = enabled; }
  void Shutdown(DesktopShutdownCheckpoint *checkpoint = nullptr);

  /// Initializes the window manager with the specified parameters.
  /// \param Core The core instance.
  /// \param World The world instance.
  /// \param Geometries The geometry engine instance.
  /// \param Views The view engine instance.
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

  /// Сброс ПКМ-обзора (например при Esc → меню).
  void ResetGameplayMouseCapture();
  /// Сброс LMB/RMB place-break state after projection change.
  void CancelGameplayPointerInteraction();

  void SetSkyColor(float r, float g, float b, float a = 1.0f);
  void SetSkyColor(const glm::vec4 &color);
  glm::vec4 GetSkyColor() const;
  void SetGradientSky(bool useGradient);
  bool IsGradientSky() const;

  /// Apply VSync / present settings from Core render config (after Startup).
  void ApplyPresentSettings();

private:
  void RecordFrameTiming(double swap_wait_ms, double frame_wall_ms);
  static void FramebufferSizeCallback(GLFWwindow *window, int width,
                                      int height);
  static void KeyCallback(GLFWwindow *window, int key, int scancode, int Action,
                          int Mods);
  static void MouseButtonCallback(GLFWwindow *window, int Button, int Action,
                                  int Mods);
  static void CursorPosCallback(GLFWwindow *window, double xpos, double ypos);
  static void ScrollCallback(GLFWwindow *window, double Xoffset,
                             double Yoffset);
  static void ErrorCallback(int error, const char *description);
  static void WindowCloseCallback(GLFWwindow *window);

  void ProcessInput();
  void Render();
  void Update();
  void SetupCallbacks();
  void InitializeOpenGL();

  void HandleKeyEvent(KeyCode key, KeyState state, int Mods);
  void HandleMouseButtonEvent(MouseButton Button, bool Pressed, glm::vec2 pos);
  void HandleMouseMoveEvent(glm::vec2 pos, glm::vec2 delta);
  void HandleWindowResizeEvent(int width, int height);

  void RenderUI();
  void RenderHelpText();

private: // Instances of core systems
  std::shared_ptr<UCore> Core;
  std::shared_ptr<UGeometryEngine> Geometries;
  std::shared_ptr<UViewEngine> Views;
  std::shared_ptr<UWorld> World;
  std::shared_ptr<UInputManager> InputManager;
  std::shared_ptr<UTextRenderer> TextRenderer;
  std::shared_ptr<UApplication> Application;

  std::unique_ptr<UBlockInputController> BlockInput;
  friend struct WindowCaptureGpuStorageProbe;
  friend void RunSaveErrorUiProbe(UApplication &application, UCore &core,
                                  UDesktopPlatformWindow &desktop);
  void SetFlightCaptureMemoryProbe(PngAllocationObserver observer);
  FlightCaptureCpuStorage InspectFlightCaptureCpuStorage() const;
  bool QueueFlightCapture(const std::filesystem::path &path, uint32_t index,
                          float cameraX, float cameraY, GLenum source, std::optional<FlightCaptureReceipt> receipt = std::nullopt);
  void StopFlightCapture(FlightCaptureGpuCheckpoint *checkpoint = nullptr);
  std::unique_ptr<UFlightCaptureService> FlightCapture;
  std::optional<unsigned> PendingDiagnosticCapture;
  unsigned DiagnosticCapturesQueued{0};

private: // Window and rendering state
  GLFWwindow *Window;

  int WindowWidth;
  int WindowHeight;

  bool IsRunning;
  bool IsInitialized;

  std::chrono::high_resolution_clock::time_point LastFrameTime;
  std::chrono::steady_clock::time_point LastAutosaveTime;
  std::chrono::steady_clock::time_point AutosaveRetryAt{};
  /// Dig/place Immediate must not collide with cooperative save (manual
  /// 215711).
  static constexpr double KAutosaveIntervalSec = 180.0;
  static constexpr double KEditHotStickySec = 1.5;
  /// Budgeted cooperative autosave (avoids multi-second hitch in Update).
  bool AutosaveEnabled{true};
  bool AutosaveRequested{false};
  bool AutosaveInProgress{false};
  bool SeenInGameForAutosave{false};
  std::chrono::steady_clock::time_point EditHotUntil{};
  double DeltaTime;

  bool IsEditHotForAutosave() const;
  void RefreshEditHotSticky();
  void TickAutosaveTimer(std::chrono::steady_clock::time_point now);
  void TickBudgetedAutosave(std::chrono::steady_clock::time_point now =
                                std::chrono::steady_clock::now());

  glm::vec4 SkyColor;
  bool UseGradientSky;
  std::function<bool()> StopPredicate;
  std::unordered_map<int, bool> AutopilotKeys;
};

} // namespace cutum

#endif // WINDOWMANAGER_H
