#ifndef ANDROID_PLATFORM_WINDOW_H
#define ANDROID_PLATFORM_WINDOW_H

#include "App/FrameLoopCoordinator.h"
#include "App/Platform/IUPlatformWindow.h"
#include "App/Platform/TouchInputBridge.h"
#include "Game/Interaction/BlockInputController.h"
#include "egl_context.h"

#include <array>
#include <chrono>
#include <game-activity/GameActivityEvents.h>

struct android_app;
struct android_input_buffer;
struct GameActivityMotionEvent;

namespace cutum
{

class UAndroidPlatformWindow : public IUPlatformWindow
{
public:
  explicit UAndroidPlatformWindow(android_app *app);

  bool Initialize(int width, int height, const char *title) override;
  bool InitEgl(android_app *app);
  void OnAppCmd(int32_t cmd);
  void Run() override;
  void Shutdown() override;
  void PollEvents() override;
  void SwapBuffers() override;
  glm::ivec2 GetFramebufferSize() const override;
  bool ShouldClose() const override;

  void SetInstances(std::shared_ptr<UCore> core, std::shared_ptr<UWorld> world,
                    std::shared_ptr<UGeometryEngine> geometries,
                    std::shared_ptr<UViewEngine> views) override;
  void SetApplication(std::shared_ptr<UApplication> application) override;
  void SetTextRenderer(std::shared_ptr<UTextRenderer> text_renderer) override;

  void ProcessFrame();
  void ProcessInputBuffer(struct android_input_buffer *buffer);
  bool HandleGameMotionEvent(const GameActivityMotionEvent &event);
  bool HasSurface() const { return Egl.HasSurface(); }

private:
  void CancelTouchInput();
  void DrainAndroidInputBuffer();
  void ProcessInput();
  void Render();

  android_app *App;
  EglContext Egl;
  UTouchInputBridge Touch;
  UFrameLoopCoordinator FrameLoop;
  std::unique_ptr<UBlockInputController> BlockInput;
  std::shared_ptr<UCore> Core;
  std::shared_ptr<UWorld> World;
  std::shared_ptr<UGeometryEngine> Geometries;
  std::shared_ptr<UViewEngine> Views;
  std::shared_ptr<UTextRenderer> TextRenderer;
  std::shared_ptr<UApplication> Application;
  bool Running{true};
  bool Initialized{false};
  int Width{1280};
  int Height{720};
  int LastDensityDpi{0};
  int LastUiWidth{0};
  int LastUiHeight{0};
  double FrameDeltaTime{0.0};
  std::chrono::high_resolution_clock::time_point LastFrame;
  std::array<bool, UTouchInputBridge::kMaxPointers> UiPointerCapture{};
};

} // namespace cutum

#endif
