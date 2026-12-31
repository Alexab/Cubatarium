#include "App/Platform/WindowManager.h"

#include "App/Application.h"
#include "App/Core.h"
#include "App/Diagnostics/FramePerfMonitor.h"
#include "App/Platform/CursorCapture.h"
#include "App/Platform/DesktopShutdownCheckpoint.h"
#include "App/Platform/FlightCaptureGpuCheckpoint.h"
#include "App/Platform/InputManager.h"
#include "App/Settings/AppState.h"
#include "Core/Diagnostics/DiagnosticCameraStep.h"
#include "Core/FrameStageWatchdog.h"
#include "Core/Memory/NativeThreadStack.h"
#include "Core/Memory/ScopedPngEncoder.h"
#include "Core/Platform/Log.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Diagnostics/CreaturePassTimingProbe.h"
#include "Creatures/Visual/CreatureBonePaletteGpu.h"
#include "Creatures/Visual/CreatureMeshGpuCache.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Game/CreatureVisualQaSpawner.h"
#include "Game/Interaction/BlockInputController.h"
#include "Game/ModePolicy.h"
#include "Game/WorldGameMode.h"
#include "Gpu/RenderBackendCaps.h"
#include "Gui/Core/GuiMetrics.h"
#include "Render/Items/ItemGltfTextureCache.h"
#include "Render/Camera/Camera.h"
#include "Render/Diagnostics/WestTransparentContextGuard.h"
#include "Render/Engine/DynamicMeshStorage.h"
#include "Render/Engine/GeometryEngine.h"
#include "Render/Engine/ViewEngine.h"
#include "Render/Gl/PersistentComputeStorage.h"
#include "Render/Mesh/GpuMeshPipeline.h"
#include "Render/Textures/TextureCube.h"
#include "ThirdParty/stb_image.h"
#include "World/Core/World.h"
#include "World/Diagnostics/Profile.h"
#include "World/Mesh/WorldMeshService.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <sstream>
#include <string_view>
#include <tuple>
#include <utility>

namespace cutum
{

namespace
{

glm::ivec2 CursorToFramebufferPixels(GLFWwindow *window, float x, float y)
{
  if (!window)
  {
    return {static_cast<int>(x), static_cast<int>(y)};
  }
  int fbW = 0;
  int fbH = 0;
  int winW = 0;
  int winH = 0;
  glfwGetFramebufferSize(window, &fbW, &fbH);
  glfwGetWindowSize(window, &winW, &winH);
  if (winW <= 0 || winH <= 0 || fbW <= 0 || fbH <= 0)
  {
    return {static_cast<int>(x), static_cast<int>(y)};
  }
  const float sx = static_cast<float>(fbW) / static_cast<float>(winW);
  const float sy = static_cast<float>(fbH) / static_cast<float>(winH);
  return {static_cast<int>(x * sx), static_cast<int>(y * sy)};
}

void TrySetWindowIcon(GLFWwindow *window)
{
  if (!window)
  {
    return;
  }
  const char *paths[] = {"icon.png", "resources/branding/icon-64.png"};
  for (const char *path : paths)
  {
    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char *pixels = stbi_load(path, &width, &height, &channels, 4);
    if (!pixels || width <= 0 || height <= 0)
    {
      continue;
    }
    GLFWimage image{};
    image.width = width;
    image.height = height;
    image.pixels = pixels;
    glfwSetWindowIcon(window, 1, &image);
    stbi_image_free(pixels);
    return;
  }
}

} // namespace

UWindowManager::UWindowManager()
    : BlockInput(std::make_unique<UBlockInputController>()), Window(nullptr),
      WindowWidth(1280), WindowHeight(720), IsRunning(false),
      IsInitialized(false), DeltaTime(0.0), SkyColor(0.5f, 0.7f, 1.0f, 1.0f),
      UseGradientSky(true)
{
  LastFrameTime = std::chrono::high_resolution_clock::now();
}

UWindowManager::~UWindowManager() { Shutdown(); }

bool UWindowManager::Initialize(int width, int height, const char *title,
                                bool visible)
{
  glfwSetErrorCallback(ErrorCallback);

  if (!glfwInit())
  {
    CubatariumLogError("Window", "Failed to initialize GLFW");
    return false;
  }

  const char *writerPath = std::getenv("CUBA_FLIGHT_QA_RECORD_WRITERS");
  const char *writerCase = std::getenv("CUBA_FLIGHT_QA_RECORD_WRITER_CASE");
  const bool coordinatorGpuQa = writerPath && *writerPath && writerCase &&
                                std::string(writerCase) == "coordinator-O37";

  auto createWindow = [&](int major, bool multisample) -> GLFWwindow *
  {
    glfwDefaultWindowHints();
    glfwWindowHint(GLFW_VISIBLE, visible ? GLFW_TRUE : GLFW_FALSE);
    if (!visible && title && std::string_view(title) == "flight-sim")
    {
      glfwWindowHint(GLFW_DECORATED, GLFW_FALSE);
      glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
    }
    if (visible)
    {
      glfwWindowHint(GLFW_FOCUS_ON_SHOW, GLFW_TRUE);
    }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, major);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_SAMPLES, multisample ? 4 : 0);
#ifdef __APPLE__
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#endif
    return glfwCreateWindow(width, height, title, nullptr, nullptr);
  };

  Window = createWindow(4, false);
  if (!Window)
  {
    Window = createWindow(4, true);
  }
  if (!Window && !coordinatorGpuQa)
  {
    CubatariumLogInfo("Window",
                      "OpenGL 4.3 unavailable, retrying with 3.3 Core");
    Window = createWindow(3, false);
    if (!Window)
    {
      Window = createWindow(3, true);
    }
  }
  if (!Window)
  {
    CubatariumLogError(
        "Window",
        coordinatorGpuQa
            ? "Failed to create required QA OpenGL 4.3 Core window."
            : "Failed to create OpenGL 3.3 window. Install or update your GPU "
              "driver (OpenGL 3.3 Core required).");
    glfwTerminate();
    return false;
  }

  TrySetWindowIcon(Window);

  int fbW = width;
  int fbH = height;
  glfwGetFramebufferSize(Window, &fbW, &fbH);
  WindowWidth = fbW > 0 ? fbW : width;
  WindowHeight = fbH > 0 ? fbH : height;
  glfwGetWindowContentScale(Window, &ContentScaleX, &ContentScaleY);
  UiMetricsDirty = true;

  glfwMakeContextCurrent(Window);
  glfwSwapInterval(0);
  CubatariumLogInfo("Window", "SwapInterval set to 0 (vsync off)");

#ifndef __ANDROID__
  if (glewInit() != GLEW_OK)
  {
    CubatariumLogError("Window", "Failed to initialize GLEW");
    const auto retiredTransparentContext =
        reinterpret_cast<uintptr_t>(Window);
    glfwDestroyWindow(Window);
    west_transparent_guard::ContextDestroyed(retiredTransparentContext);
    Window = nullptr;
    glfwTerminate();
    return false;
  }
  RefreshRenderBackendCapsFromGl();
#endif

  west_transparent_guard::ContextCreated(reinterpret_cast<uintptr_t>(Window));
  InitializeOpenGL();

  InputManager = std::make_shared<UInputManager>();
  SetupCallbacks();
  InputManager->Initialize(Window);

  if (visible)
  {
    glfwShowWindow(Window);
    glfwFocusWindow(Window);
    CubatariumLogInfo("Window",
                      glfwGetWindowAttrib(Window, GLFW_VISIBLE) == GLFW_TRUE
                          ? "Visible window shown"
                          : "Visible window request did not take effect");
  }

  IsInitialized = true;
  return true;
}

void UWindowManager::InitializeOpenGL()
{
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LESS);
  glDisable(GL_MULTISAMPLE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glClearColor(SkyColor.r, SkyColor.g, SkyColor.b, SkyColor.a);
  glViewport(0, 0, WindowWidth, WindowHeight);
}

void UWindowManager::SetupCallbacks()
{
  glfwSetFramebufferSizeCallback(Window,
                                 UInputManager::GLFWFramebufferSizeCallback);
  glfwSetKeyCallback(Window, UInputManager::GLFWKeyCallback);
  glfwSetMouseButtonCallback(Window, UInputManager::GLFWMouseButtonCallback);
  glfwSetCursorPosCallback(Window, UInputManager::GLFWCursorPosCallback);
  glfwSetScrollCallback(Window, UInputManager::GLFWScrollCallback);
  glfwSetErrorCallback(ErrorCallback);
  glfwSetWindowCloseCallback(Window, WindowCloseCallback);
  glfwSetWindowUserPointer(Window, this);

  glfwSetWindowFocusCallback(
      Window,
      [](GLFWwindow *win, int focused)
      {
        auto *self =
            static_cast<UWindowManager *>(glfwGetWindowUserPointer(win));
        if (self && self->Application)
        {
          self->Application->HandleWindowFocus(focused == GLFW_TRUE);
        }
      });

  glfwSetWindowContentScaleCallback(
      Window,
      [](GLFWwindow *win, float xscale, float yscale)
      {
        auto *self =
            static_cast<UWindowManager *>(glfwGetWindowUserPointer(win));
        if (self)
        {
          self->ContentScaleX = xscale;
          self->ContentScaleY = yscale;
          self->UiMetricsDirty = true;
        }
      });

  InputManager->SetKeyCallback([this](KeyCode key, KeyState state, int Mods)
                               { HandleKeyEvent(key, state, Mods); });
  InputManager->SetMouseButtonCallback(
      [this](MouseButton Button, bool Pressed, glm::vec2 pos)
      { HandleMouseButtonEvent(Button, Pressed, pos); });
  InputManager->SetMouseMoveCallback([this](glm::vec2 pos, glm::vec2 delta)
                                     { HandleMouseMoveEvent(pos, delta); });
  InputManager->SetWindowResizeCallback(
      [this](int width, int height)
      { HandleWindowResizeEvent(width, height); });
  InputManager->SetMouseScrollCallback(
      [this](double Xoffset, double Yoffset)
      {
        if (!Application)
        {
          return;
        }
        const glm::vec2 pos = InputManager->GetMousePosition();
        const glm::ivec2 fbPos =
            CursorToFramebufferPixels(Window, pos.x, pos.y);
        if (Application->RouteScroll(Xoffset, Yoffset, fbPos.x, fbPos.y))
        {
          return;
        }
        if (World)
        {
          if (auto camera = World->GetCurrentUserCamera())
          {
            camera->UpdateMouseScroll(Xoffset, Yoffset);
          }
        }
      });

  glfwSetCharCallback(Window,
                      [](GLFWwindow *win, unsigned int Codepoint)
                      {
                        auto *self = static_cast<UWindowManager *>(
                            glfwGetWindowUserPointer(win));
                        if (self && self->Application)
                        {
                          self->Application->RouteChar(Codepoint);
                        }
                      });
}

void UWindowManager::ApplyPresentSettings()
{
  if (!Window || !Core)
  {
    return;
  }
  const bool vsync =
      Core->GetRenderSettings().VSync && !std::getenv("CUBA_ITEM_PERF_QA");
  const int interval = vsync ? 1 : 0;
  glfwSwapInterval(interval);
  CubatariumLogInfo("Window", std::string("ApplyPresentSettings vsync=") +
                                  (vsync ? "true" : "false") +
                                  " SwapInterval=" + std::to_string(interval));
}

FrameLoopContext UWindowManager::MakeFrameLoopContext() const
{
  FrameLoopContext ctx;
  ctx.Core = Core.get();
  ctx.World = World;
  ctx.Geometries = Geometries;
  ctx.Views = Views.get();
  ctx.Application = Application.get();
  ctx.BlockInput = BlockInput.get();
  ctx.DesktopWindow = Window;
  return ctx;
}

void UWindowManager::Run(FlightCaptureGpuCheckpoint *captureCheckpoint)
{
  if (!IsInitialized)
  {
    std::cerr << "WindowManager not initialized" << std::endl;
    return;
  }

  IsRunning = true;
  ApplyPresentSettings();
  UFramePerfMonitor::EnsureSession();
  UWindowFlightSession flightSession(FlightDiagnostics, World.get(),
                                     captureCheckpoint);

  while ((!glfwWindowShouldClose(Window) &&
          !(Application && Application->IsQuitRequested())) &&
         IsRunning)
  {
    flightSession.BeginFrame(World.get());
    const auto frameBegin = std::chrono::high_resolution_clock::now();
    DeltaTime =
        std::chrono::duration<double>(frameBegin - LastFrameTime).count();
    LastFrameTime = frameBegin;

    {
      UFrameStageWatchdog::Scope stage("window.poll_events");
      glfwPollEvents();
    }

    UFrameLoopCoordinator::PrepareFrameDelta(World.get(), DeltaTime);

    bool stopBeforeUpdate = false;
    {
      UFrameStageWatchdog::Scope stage("window.stop_predicate");
      stopBeforeUpdate = StopPredicate && StopPredicate();
    }
    if (stopBeforeUpdate)
    {
      IsRunning = false;
      break;
    }

    const FrameLoopContext loopCtx = MakeFrameLoopContext();
    FrameLoop.TickFrame(loopCtx, DeltaTime, [this]() { ProcessInput(); });

    CUBA_FRAME_MARK;
    const auto renderBegin = std::chrono::high_resolution_clock::now();
    {
      UFrameStageWatchdog::Scope stage("window.render");
      flightSession.RenderFrame(Window, World.get(), Application.get(),
                                [this]() { Render(); });
    }
    if (World)
    {
      World->SetLastRenderTotalMs(
          std::chrono::duration<double, std::milli>(
              std::chrono::high_resolution_clock::now() - renderBegin)
              .count());
    }

    flightSession.AfterRenderBeforeSwap(Window, World.get(), Application.get());

    const auto swapBegin = std::chrono::high_resolution_clock::now();
    {
      UFrameStageWatchdog::Scope stage("window.swap_buffers");
      glfwSwapBuffers(Window);
    }
    const auto swapEnd = std::chrono::high_resolution_clock::now();

    flightSession.AfterSwap(Window, World.get());

    const auto frameEnd = std::chrono::high_resolution_clock::now();
    const double swapWaitMs =
        std::chrono::duration<double, std::milli>(swapEnd - swapBegin).count();
    const double frameWallMs =
        std::chrono::duration<double, std::milli>(frameEnd - frameBegin)
            .count();
    UFrameLoopCoordinator::RecordFrameTiming(loopCtx, swapWaitMs, frameWallMs);
  }

  flightSession.Finalize();
  UCreaturePassTimingProbe::ShutdownSession();
  UFramePerfMonitor::Shutdown();
}

bool UWindowManager::QueueFlightCapture(
    const std::filesystem::path &path, uint32_t index, float cameraX,
    float cameraY, GLenum source, std::optional<FlightCaptureReceipt> receipt)
{
  return FlightDiagnostics.QueueFlightCapture(Window, path, index, cameraX,
                                              cameraY, source,
                                              std::move(receipt));
}

void UWindowManager::InspectFlightCaptureGpuBuffers(
    TerrainGpuBufferCensus &out) const
{
  FlightDiagnostics.InspectFlightCaptureGpuBuffers(out);
}

void UWindowManager::SetFlightCaptureMemoryProbe(PngAllocationObserver observer)
{
  FlightDiagnostics.SetFlightCaptureMemoryProbe(observer);
}

FlightCaptureCpuStorage UWindowManager::InspectFlightCaptureCpuStorage() const
{
  return FlightDiagnostics.InspectFlightCaptureCpuStorage();
}

void UWindowManager::StopFlightCapture(FlightCaptureGpuCheckpoint *checkpoint)
{
  FlightDiagnostics.StopFlightCapture(checkpoint);
}

bool UWindowManager::IsDiagnosticCaptureReady()
{
  return FlightDiagnostics.IsDiagnosticCaptureReady();
}

void UWindowManager::SetStopPredicate(std::function<bool()> predicate)
{
  StopPredicate = std::move(predicate);
}

void UWindowManager::SetAutopilotKey(KeyCode key, bool held)
{
  AutopilotKeys[static_cast<int>(key)] = held;
}

void UWindowManager::ClearAutopilotKeys() { AutopilotKeys.clear(); }

void UWindowManager::ProcessInput()
{
  InputManager->Update();

  if (Application && Application->WantsCaptureKeyboard())
  {
    if (World)
    {
      if (auto camera = World->GetCurrentUserCamera())
      {
        camera->ResetAllKeyStatus();
      }
    }
    return;
  }

  if (World && Application && Application->GetState() == AppState::InGame)
  {
    auto camera = World->GetCurrentUserCamera();
    if (camera)
    {
      auto keyDown = [this](KeyCode key) -> bool
      {
        if (InputManager->IsKeyPressed(key))
        {
          return true;
        }
        if (Window && glfwGetKey(Window, static_cast<int>(key)) == GLFW_PRESS)
        {
          return true;
        }
        const auto it = AutopilotKeys.find(static_cast<int>(key));
        return it != AutopilotKeys.end() && it->second;
      };
      const bool shiftDown =
          keyDown(KeyCode::Key_Shift) ||
          (Window && glfwGetKey(Window, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS);
      const bool leftCtrlDown = keyDown(KeyCode::Key_Ctrl);
      const bool rightCtrlDown =
          Window && glfwGetKey(Window, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS;
      camera->UpdateKeyStatus(static_cast<int>(KeyCode::Key_W),
                              keyDown(KeyCode::Key_W));
      camera->UpdateKeyStatus(static_cast<int>(KeyCode::Key_S),
                              keyDown(KeyCode::Key_S));
      camera->UpdateKeyStatus(static_cast<int>(KeyCode::Key_A),
                              keyDown(KeyCode::Key_A));
      camera->UpdateKeyStatus(static_cast<int>(KeyCode::Key_D),
                              keyDown(KeyCode::Key_D));
      camera->UpdateKeyStatus(static_cast<int>(KeyCode::Key_Space),
                              keyDown(KeyCode::Key_Space));
      camera->UpdateKeyStatus(GLFW_KEY_LEFT_SHIFT, shiftDown);
      camera->UpdateKeyStatus(GLFW_KEY_RIGHT_SHIFT, shiftDown);
      camera->UpdateKeyStatus(GLFW_KEY_LEFT_CONTROL, leftCtrlDown);
      camera->UpdateKeyStatus(GLFW_KEY_RIGHT_CONTROL, rightCtrlDown);
    }
  }
}

void UWindowManager::Render()
{
  const auto &pendingCapture = FlightDiagnostics.GetPendingDiagnosticCapture();
  const char *animation = DiagnosticCameraStepActive && pendingCapture
                              ? std::getenv("CUBA_QHD_OPTICS_ANIMATION")
                              : nullptr;
  const ScopedDiagnosticAnimation sample(
      (animation && animation[0] == '1' && !animation[1]) ||
          (DiagnosticSteadyViewsActive && pendingCapture),
      pendingCapture.value_or(0));
  if (pendingCapture && Geometries)
  {
    Geometries->RequestDiagnosticPixelProbe();
  }
  if (World)
  {
    World->SetLastRenderWindowSetupMs(0.0);
  }
  if (Application)
  {
    const auto setupBegin = std::chrono::high_resolution_clock::now();
    Application->SetWindow(Window);
    if (Window && UiMetricsDirty && WindowWidth > 0 && WindowHeight > 0)
    {
      PlatformUiMetrics platform;
      platform.ContentScaleX = ContentScaleX;
      platform.ContentScaleY = ContentScaleY;
      platform.ScreenWidthPx = WindowWidth;
      platform.ScreenHeightPx = WindowHeight;
      Application->UpdateUiScale(WindowWidth, WindowHeight, platform);
      UiMetricsDirty = false;
    }
    if (World)
    {
      World->SetLastRenderWindowSetupMs(
          std::chrono::duration<double, std::milli>(
              std::chrono::high_resolution_clock::now() - setupBegin)
              .count());
    }
    Application->RenderFrame(WindowWidth, WindowHeight,
                             Views ? Views->GetDurationUpdateMks() : 0.0);
    return;
  }

  if (Geometries)
  {
    Geometries->PrepareFrameRendering();
    const glm::vec4 clearColor = Geometries->GetSkyColor();
    glClearColor(clearColor.r, clearColor.g, clearColor.b, clearColor.a);
  }
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

  if (Geometries && Views)
  {
    Geometries->Paint(WindowWidth, WindowHeight,
                      static_cast<double>(Views->GetDurationUpdateMks()));
  }
}

void UWindowManager::HandleKeyEvent(KeyCode key, KeyState state, int Mods)
{
  const int glfwKey = static_cast<int>(key);
  int glfwAction = GLFW_RELEASE;
  if (state == KeyState::Pressed)
  {
    glfwAction = GLFW_PRESS;
  }
  else if (state == KeyState::Repeated)
  {
    glfwAction = GLFW_REPEAT;
  }
  if (Application && Application->RouteKey(glfwKey, glfwAction, Mods))
  {
    return;
  }
  if (Application && Application->WantsCaptureKeyboard())
  {
    return;
  }
  if (!World || (Application && Application->GetState() != AppState::InGame))
  {
    return;
  }

  const bool keyDown =
      (state == KeyState::Pressed || state == KeyState::Repeated);
  if (auto camera = World->GetCurrentUserCamera())
  {
    camera->UpdateKeyStatus(static_cast<int>(key), keyDown);
    if (static_cast<int>(key) == GLFW_KEY_RIGHT_SHIFT)
    {
      camera->UpdateKeyStatus(GLFW_KEY_LEFT_SHIFT, keyDown);
    }
  }

  if (state != KeyState::Pressed)
  {
    return;
  }
  if (key == KeyCode::Key_Space)
  {
    if (auto camera = World->GetCurrentUserCamera())
    {
      CreatureHabitat habitat = CreatureHabitat::Terrestrial;
      if (UCreature *controlled = World->GetControlledCreature())
      {
        if (const CreatureDefinition *def =
                World->GetCreatureDefinition(controlled->GetTypeId()))
        {
          habitat = def->habitat;
        }
      }
      if (ModePolicy::AllowsFlight(World->GetGameMode(), habitat) &&
          camera->TryToggleFlightOnDoubleSpace() && Geometries)
      {
        const std::string msg =
            camera->GetFreeMove()
                ? "Flight ON (Space up, Shift down, 2xSpace off)"
                : "Flight mode OFF";
        Geometries->ShowTransientMessage(msg, 2.5);
      }
    }
  }
  else if (key == KeyCode::Key_F12)
  {
#ifndef __ANDROID__
    if (Application && World &&
        ModePolicy::AllowsQaSpawner(World->GetGameMode()))
    {
      UCreatureVisualQaSpawner spawner(*World);
      const bool batch = (Mods & GLFW_MOD_SHIFT) != 0;
      const CreatureVisualQaSpawnResult spawnResult =
          batch ? spawner.SpawnAllInGrid() : spawner.SpawnNextSpecies();
      if (Geometries)
      {
        Geometries->ShowTransientMessage(spawnResult.Message, 2.5);
      }
    }
#endif
  }
  else if (key == KeyCode::Key_Delete)
  {
    if (BlockInput)
    {
      BlockInputContext ctx;
      ctx.World = World;
      ctx.Geometries = Geometries.get();
      ctx.Ui = Core ? &Core->GetUiSettings() : nullptr;
      ctx.Window = Window;
      ctx.App = Application.get();
      BlockInput->OnKeyDelete(ctx);
    }
  }
  else if (key == KeyCode::Key_F8 &&
           !ModePolicy::AllowsWorldDebugKeys(
               World->GetGameMode(), Core && Core->GetUiSettings().DebugTools))
  {
    if (Geometries)
    {
      Geometries->ShowTransientMessage("Weather control is Creative-only", 2.0);
    }
  }
  else if (key == KeyCode::Key_F8)
  {
    const UWorld::WeatherType current = World->GetEnvironmentState().Weather;
    UWorld::WeatherType next = UWorld::WeatherType::Clear;
    switch (current)
    {
    case UWorld::WeatherType::Clear:
      next = UWorld::WeatherType::Rain;
      break;
    case UWorld::WeatherType::Rain:
      next = UWorld::WeatherType::Storm;
      break;
    case UWorld::WeatherType::Storm:
      next = UWorld::WeatherType::Snow;
      break;
    case UWorld::WeatherType::Snow:
      next = UWorld::WeatherType::Cloudy;
      break;
    case UWorld::WeatherType::Cloudy:
    default:
      next = UWorld::WeatherType::Clear;
      break;
    }
    World->SetWeather(next, 1.2f);
    World->SetWeatherOverlayEnabled(true);
    World->SetWeatherParticlesEnabled(true);
    if (Geometries)
    {
      Geometries->ShowTransientMessage(
          "Weather: " + UWorld::WeatherTypeToString(next), 2.2);
    }
  }
  else if (key == KeyCode::Key_F9)
  {
    if (Geometries)
    {
      Geometries->SetShowHud(!Geometries->GetShowHud());
    }
  }
  else if (key == KeyCode::Key_F10)
  {
    if (Geometries)
    {
      Geometries->SetShowPerformance(!Geometries->GetShowPerformance());
    }
  }
  else if (key == KeyCode::Key_F11)
  {
    if (Geometries)
    {
      Geometries->SetShowCrosshair(!Geometries->GetShowCrosshair());
    }
  }
}

void UWindowManager::ResetGameplayMouseCapture()
{
  if (World && Window)
  {
    double x = 0.0;
    double y = 0.0;
    glfwGetCursorPos(Window, &x, &y);
    double fbX = x;
    double fbY = y;
    CursorWindowToFramebuffer(Window, x, y, fbX, fbY);
    if (auto camera = World->GetCurrentUserCamera())
    {
      camera->ResetMouseMove(fbX, fbY);
    }
  }
}

void UWindowManager::CancelGameplayPointerInteraction()
{
  if (!BlockInput || !World)
  {
    return;
  }
  BlockInputContext ctx;
  ctx.World = World;
  ctx.Geometries = Geometries.get();
  ctx.Ui = Core ? &Core->GetUiSettings() : nullptr;
  ctx.Window = Window;
  ctx.App = Application.get();
  BlockInput->CancelPointerInteraction(ctx);
}

void UWindowManager::HandleMouseButtonEvent(MouseButton Button, bool Pressed,
                                            glm::vec2 pos)
{
  const glm::ivec2 fbPos = CursorToFramebufferPixels(Window, pos.x, pos.y);
  const int glfwButton = Button == MouseButton::Left ? GLFW_MOUSE_BUTTON_LEFT
                         : Button == MouseButton::Right
                             ? GLFW_MOUSE_BUTTON_RIGHT
                             : GLFW_MOUSE_BUTTON_MIDDLE;

  if (Application &&
      Application->RouteMouseButton(glfwButton, Pressed, fbPos.x, fbPos.y))
  {
    return;
  }
  if (!World || !BlockInput ||
      (Application && Application->GetState() != AppState::InGame))
  {
    return;
  }
  if (Application && Application->WantsCaptureMouse())
  {
    const bool allowPlace = Button == MouseButton::Left && !Pressed &&
                            Application->AllowsWorldMousePlacement();
    if (!allowPlace)
    {
      return;
    }
  }

  BlockInputContext ctx;
  ctx.World = World;
  ctx.Geometries = Geometries.get();
  ctx.Ui = Core ? &Core->GetUiSettings() : nullptr;
  ctx.Window = Window;
  ctx.App = Application.get();
  BlockInput->OnMouseButton(
      Button, Pressed,
      glm::vec2(static_cast<float>(fbPos.x), static_cast<float>(fbPos.y)), ctx);
}

void UWindowManager::HandleMouseMoveEvent(glm::vec2 pos, glm::vec2 delta)
{
  const glm::ivec2 fbPos = CursorToFramebufferPixels(Window, pos.x, pos.y);
  if (Application && Application->RouteMouseMove(fbPos.x, fbPos.y))
  {
    return;
  }
  if (!World || !BlockInput ||
      (Application && Application->GetState() != AppState::InGame) ||
      (Application && Application->WantsCaptureMouse()))
  {
    return;
  }

  BlockInputContext ctx;
  ctx.World = World;
  ctx.Geometries = Geometries.get();
  ctx.Ui = Core ? &Core->GetUiSettings() : nullptr;
  ctx.Window = Window;
  ctx.App = Application.get();
  BlockInput->OnMouseMove(
      glm::vec2(static_cast<float>(fbPos.x), static_cast<float>(fbPos.y)),
      delta, ctx);
}

void UWindowManager::HandleWindowResizeEvent(int width, int height)
{
  if (width > 0 && height > 0)
  {
    WindowWidth = width;
    WindowHeight = height;
    UiMetricsDirty = true;
  }
  glViewport(0, 0, width, height);

  if (Views)
  {
    if (auto camera = Views->GetActiveCamera())
    {
      camera->SetViewportSize(width, height);
    }
  }
  if (World)
  {
    if (auto camera = World->GetCurrentUserCamera())
    {
      camera->SetViewportSize(width, height);
    }
  }
  if (TextRenderer)
  {
    TextRenderer->SetWindowSize(width, height);
  }
}

void UWindowManager::SetInstances(std::shared_ptr<UCore> core,
                                  std::shared_ptr<UWorld> world,
                                  std::shared_ptr<UGeometryEngine> geometries,
                                  std::shared_ptr<UViewEngine> views)
{
  Core = std::move(core);
  World = std::move(world);
  Geometries = std::move(geometries);
  Views = std::move(views);
}

void UWindowManager::SetApplication(std::shared_ptr<UApplication> application)
{
  Application = std::move(application);
  UiMetricsDirty = true;
}

void UWindowManager::SetTextRenderer(
    std::shared_ptr<UTextRenderer> text_renderer)
{
  TextRenderer = std::move(text_renderer);
  if (TextRenderer)
  {
    TextRenderer->SetWindowSize(WindowWidth, WindowHeight);
  }
}

void UWindowManager::Shutdown(DesktopShutdownCheckpoint *checkpoint)
{
  if (!IsInitialized)
  {
    return;
  }

  if (InputManager)
  {
    InputManager->Shutdown();
  }
  if (Window)
  {
    glfwMakeContextCurrent(Window);
  }

  TerrainGpuBufferCensus shutdownBuffers;
  RenderImageCensus shutdownImages;
  using Owners =
      std::tuple<std::weak_ptr<UApplication>, std::weak_ptr<UCore>,
                 std::weak_ptr<UGeometryEngine>, std::weak_ptr<UWorld>,
                 std::weak_ptr<UTextRenderer>, std::weak_ptr<UViewEngine>>;
  std::optional<Owners> owners;
  if (checkpoint && Window && glfwGetCurrentContext() == Window)
  {
    checkpoint->contextBefore = true;
    owners.emplace(Application, Core, Geometries, World, TextRenderer, Views);
    checkpoint->ownersBefore = std::apply(
        [](const auto &...owner) { return std::array{!owner.expired()...}; },
        *owners);
    if (Geometries)
    {
      Geometries->InspectTerrainGpuBuffers(shutdownBuffers);
      Geometries->InspectActorGpuBuffers(shutdownBuffers);
      Geometries->InspectGeometryGpuBuffers(shutdownBuffers);
      Geometries->InspectEffectsGpuBuffers(shutdownBuffers);
      Geometries->InspectRenderImages(shutdownImages);
    }
    if (World)
    {
      if (const auto *pipeline =
              World->GetMeshService().GetCache().GetGpuMeshPipeline())
      {
        pipeline->InspectGpuBuffers(shutdownBuffers);
      }
    }
    if (Application)
    {
      Application->InspectGuiGpuBuffers(shutdownBuffers);
      Application->InspectPreviewGpuBuffers(shutdownBuffers);
      Application->InspectIconReadbackGpuBuffers(shutdownBuffers);
      Application->InspectActorGpuBuffers(shutdownBuffers);
      Application->InspectRenderImages(shutdownImages);
    }
    CreatureMeshGpuCache::Instance().InspectGpuBuffers(shutdownBuffers);
    InspectCreatureBonePaletteGpu(shutdownBuffers);
    InspectPersistentComputeGpuBuffers(shutdownBuffers);
    InspectFlightCaptureGpuBuffers(shutdownBuffers);
    if (World)
    {
      checkpoint->worldEpoch =
          World->GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    }
    checkpoint->buffersBefore =
        shutdownBuffers.Read(&checkpoint->bufferIdentities);
    if (Geometries)
    {
      checkpoint->dynamicMeshStorage = DynamicMeshStorage::Read(*Geometries);
    }
    checkpoint->imagesBefore = shutdownImages.Read();
    checkpoint->beforeOwners = ReadWindowsMemoryCheckpoint(
        WindowsMemoryDetail::ModuleImages, &checkpoint->tlsHistory);
  }

  StopFlightCapture();

  if (World)
  {
    World->PrepareForShutdown();
  }
  if (Application)
  {
    Application->PrepareForShutdown();
  }

  Application.reset();
  TextRenderer.reset();
  Geometries.reset();
  Views.reset();
  World.reset();
  if (Window && glfwGetCurrentContext() == Window)
  {
    if (Core)
    {
      if (const auto atlases = Core->GetTextureCubeStorage())
      {
        atlases->Clear();
      }
      if (const auto textures = Core->GetCreatureTextureStorage())
      {
        textures->Clear();
      }
    }
    ItemGltfTextureCache::ClearForContextShutdown();
    ReleasePersistentComputeGpuStorage();
  }
  Core.reset();

  if (owners)
  {
    checkpoint->contextAfterOwners = glfwGetCurrentContext() == Window;
    checkpoint->ownersRetired = std::apply(
        [](const auto &...owner) { return std::array{owner.expired()...}; },
        *owners);
    owners.reset();
    if (checkpoint->contextAfterOwners)
    {
      checkpoint->buffersAfter = shutdownBuffers.Read();
      for (auto &buffer : checkpoint->bufferIdentities)
      {
        buffer.retired = !glIsBuffer(buffer.name);
      }
      checkpoint->imagesAfter = shutdownImages.Read();
    }
    checkpoint->afterOwners = ReadWindowsMemoryCheckpoint(
        WindowsMemoryDetail::ModuleImages, &checkpoint->tlsHistory);
  }

  if (Window)
  {
    const auto retiredTransparentContext =
        reinterpret_cast<uintptr_t>(Window);
    glfwDestroyWindow(Window);
    west_transparent_guard::ContextDestroyed(retiredTransparentContext);
    Window = nullptr;
  }

  if (checkpoint)
  {
    checkpoint->contextReleased =
        checkpoint->contextBefore && !glfwGetCurrentContext();
#ifdef _WIN32
    if (checkpoint->contextReleased && !wglGetCurrentContext())
    {
      checkpoint->gpuAfterWindowDestroy = ReadWindowsGpuMemory();
    }
#endif
  }
  glfwTerminate();
  IsInitialized = false;
  IsRunning = false;
  if (checkpoint)
  {
#ifdef _WIN32
    checkpoint->contextReleased =
        checkpoint->contextReleased && !wglGetCurrentContext();
#endif
    checkpoint->afterContext = ReadWindowsMemoryCheckpoint(
        WindowsMemoryDetail::ModuleImages, &checkpoint->tlsHistory);
  }
}

void UWindowManager::SetWindowSize(int width, int height)
{
  if (Window)
  {
    glfwSetWindowSize(Window, width, height);
  }
}

void UWindowManager::SetFullscreen(bool fullscreen)
{
  if (Window)
  {
    GLFWmonitor *monitor = glfwGetPrimaryMonitor();
    const GLFWvidmode *mode = glfwGetVideoMode(monitor);
    if (fullscreen)
    {
      glfwSetWindowMonitor(Window, monitor, 0, 0, mode->width, mode->height,
                           mode->refreshRate);
    }
    else
    {
      glfwSetWindowMonitor(Window, nullptr, 100, 100, 1280, 720, 0);
    }
  }
}

bool UWindowManager::ShouldClose() const
{
  return glfwWindowShouldClose(Window);
}

void UWindowManager::SetSkyColor(float r, float g, float b, float a)
{
  SkyColor = glm::vec4(r, g, b, a);
  glClearColor(r, g, b, a);
  if (Geometries)
  {
    Geometries->SetSkyColor(r, g, b, a);
  }
}

void UWindowManager::SetSkyColor(const glm::vec4 &color)
{
  SkyColor = color;
  glClearColor(color.r, color.g, color.b, color.a);
  if (Geometries)
  {
    Geometries->SetSkyColor(color.r, color.g, color.b, color.a);
  }
}

glm::vec4 UWindowManager::GetSkyColor() const { return SkyColor; }

void UWindowManager::SetGradientSky(bool useGradient)
{
  UseGradientSky = useGradient;
  if (Geometries)
  {
    Geometries->SetGradientSky(useGradient);
  }
}

bool UWindowManager::IsGradientSky() const { return UseGradientSky; }

void UWindowManager::ErrorCallback(int error, const char *description)
{
  std::ostringstream oss;
  oss << "GLFW error " << error << ": "
      << (description ? description : "(no description)");
  CubatariumLogInfo("GLFW", oss.str());
}

void UWindowManager::WindowCloseCallback(GLFWwindow *w)
{
  auto *self = static_cast<UWindowManager *>(glfwGetWindowUserPointer(w));
  if (self && self->Application)
  {
    if (self->Application->TryBeginShutdownFromWindowClose())
    {
      glfwSetWindowShouldClose(w, GLFW_FALSE);
      return;
    }
  }
  if (self && self->Core)
  {
    self->Core->SaveSystem("config.json");
  }
}

} // namespace cutum
