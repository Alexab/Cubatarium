#include "App/Platform/InputManager.h"
#include "App/Platform/TouchInputBridge.h"
#include "Gui/Widgets/TouchActionLayout.h"

#include <cstdlib>
#include <iostream>

namespace
{

constexpr const char *kTestName = "touch_input_bridge_lifecycle_test";

void Expect(bool cond, const char *message)
{
  if (!cond)
  {
    std::cerr << kTestName << ": " << message << std::endl;
    std::exit(1);
  }
}

void TestPointerIdNormalization()
{
  cutum::UTouchInputBridge bridge;
  Expect(bridge.NormalizePointerId(3) == 3, "stable pointer id preserved");
  Expect(bridge.NormalizePointerId(-1) == 0, "negative pointer id maps to 0");
  Expect(bridge.NormalizePointerId(99) ==
             cutum::UTouchInputBridge::kMaxPointers - 1,
         "oversized pointer id clamps to max slot");
}

void TestJoystickResetOnCancel()
{
  cutum::UTouchInputBridge bridge;
  bridge.SetJoystickActive(true);
  bridge.SetJoystickVector({0.8f, 0.6f});
  bridge.Update();
  Expect(bridge.IsKeyPressed(cutum::KeyCode::Key_W),
         "joystick forward maps to movement key");
  bridge.Reset();
  bridge.Update();
  Expect(!bridge.IsJoystickActive(), "reset clears joystick active flag");
  Expect(!bridge.IsKeyPressed(cutum::KeyCode::Key_W),
         "reset clears joystick-driven movement");
}

void TestTouchUpOutsideZoneClearsPointer()
{
  cutum::UTouchInputBridge bridge;
  bridge.SetScreenSize(1280, 720);
  bridge.OnTouchDown(7, 120.f, 500.f, true);
  bridge.OnTouchMove(7, 40.f, 520.f, true);
  bridge.OnTouchUp(7, 40.f, 520.f, false);
  bridge.Update();
  Expect(!bridge.IsMouseButtonPressed(cutum::MouseButton::Left),
         "pointer up clears mouse button state");
}

void TestMultitouchPointerIsolation()
{
  cutum::UTouchInputBridge bridge;
  bridge.SetScreenSize(1280, 720);
  bridge.OnTouchDown(2, 120.f, 500.f, true);
  bridge.OnTouchDown(5, 900.f, 200.f, true);
  bridge.OnTouchUp(2, 40.f, 520.f, false);
  bridge.Update();
  Expect(!bridge.IsMouseButtonPressed(cutum::MouseButton::Left),
         "releasing one pointer clears left button latch");
}

void TestActionOwnershipAndLayout()
{
  cutum::TouchPress press;
  Expect(press.Begin(5) && !press.Begin(3) && press.Owns(5) && !press.Owns(3),
         "only the pointer charging a throw may release it");
  Expect(press.Cancel() && !press.Cancel() && !press.Owns(5) && press.Begin(3),
         "forced release cancels once and permits the next throw");
  for (int height : {320, 480, 720, 1080})
    for (float scale : {.75f, 1.f, 1.5f})
    {
      const int width = height * 16 / 9;
      const auto px = [scale](int n) { return static_cast<int>(scale * n); };
      const auto l = cutum::MakeTouchActionLayout(width, height, px(64), px(24),
                                                   px(8), px(8), px(200), px(132));
      const int pad = std::max(l.Stick, 2 * l.Size + l.Gap);
      const int padY = height - l.Margin - l.Size - l.Gap - pad - l.Lift;
      const cutum::GuiRect look{width - l.Margin - l.Size - pad, padY, pad, pad};
      const cutum::GuiRect menu{width - l.Margin - l.Size, l.Top, l.Size, l.Size};
      for (int i = 0; i < 4; ++i)
      {
        const auto &r = l.Items[i];
        Expect(r.X >= 0 && r.Y >= 0 && r.X + r.W <= width && r.Y + r.H <= height &&
                   !r.Intersects(look) && !r.Intersects(menu),
               "actions stay inside the safe area clear of menu and look pad");
        for (int j = 0; j < i; ++j)
          Expect(!r.Intersects(l.Items[j]), "actions are disjoint");
      }
    }
}

void TestHoldAndCancel()
{
  using namespace std::chrono;
  using cutum::MouseButton;
  cutum::UTouchInputBridge bridge;
  bridge.SetBreakHoldMinSeconds(.5f);
  bridge.SetPlaceClickMaxSeconds(.2f);
  Expect(bridge.IsPlaceTap(.19f) && !bridge.IsPlaceTap(.2f) &&
             !bridge.IsPlaceTap(.45f), "respect the dead zone before a dig");
  bridge.OnTouchDown(9, 250, 300);
  const auto now = steady_clock::now();
  Expect(bridge.BreakHoldProgress(now - seconds(1)) == 0.f &&
             bridge.BreakHoldProgress(now + milliseconds(250)) >= .5f &&
             bridge.BreakHoldProgress(now + seconds(1)) == 1.f,
         "break feedback is clamped at both ends");
  bridge.Update();
  bridge.OnTouchDown(31, 900, 110, false);
  bridge.OnTouchUp(31, 900, 110);
  bridge.OnTouchDown(2, 980, 100);
  bridge.OnTouchUp(2, 980, 100);
  glm::vec2 pos{};
  Expect(bridge.IsMouseButtonPressed(MouseButton::Left) &&
             !bridge.ConsumePendingPlaceTap(pos),
         "another finger cannot drop the dig latch or place a block");
  bridge.OnTouchUp(9, 250, 300, true);
  Expect(bridge.ConsumeBlockInputCancel() &&
             !bridge.IsMouseButtonPressed(MouseButton::Left) &&
             !bridge.IsMouseButtonJustReleased(MouseButton::Left) &&
             !bridge.ConsumePendingPlaceTap(pos) && bridge.BreakHoldProgress() == 0,
         "cancel never synthesizes a click");
  bridge.OnTouchDown(1, 200, 300);
  bridge.OnTouchMove(1, 330, 300);
  bridge.OnTouchUp(1, 200, 300);
  Expect(bridge.ConsumeBlockInputCancel() && !bridge.ConsumePendingPlaceTap(pos),
         "drag out and back cancels the gesture");
  bridge.OnTouchDown(1, 200, 300);
  bridge.SetJoystickActive(true);
  Expect(bridge.BreakHoldProgress() == 0 && bridge.ConsumeBlockInputCancel(),
         "joystick cancels a held dig");
}

void TestTapBeforeFrame()
{
  using cutum::MouseButton;
  cutum::UTouchInputBridge bridge;
  glm::vec2 pos{};
  bridge.OnTouchDown(1, 200, 300);
  bridge.OnTouchUp(1, 200, 300);
  Expect(bridge.ConsumePendingPlaceTap(pos) && !bridge.ConsumePendingPlaceTap(pos) &&
             !bridge.IsMouseButtonJustPressed(MouseButton::Left) &&
             !bridge.IsMouseButtonJustReleased(MouseButton::Left),
         "one fast tap generates only one place action");
  bridge.OnTouchDown(1, 200, 300);
  bridge.Update();
  bridge.OnTouchUp(1, 200, 300);
  Expect(!bridge.IsMouseButtonJustReleased(MouseButton::Left),
         "previous-frame state must not replay a quick tap");
  bridge.CancelGestures();
  Expect(!bridge.ConsumePendingPlaceTap(pos) && bridge.ConsumeBlockInputCancel(),
         "focus loss clears queued actions");
  bridge.SetBlockedGameRegion(4, {90, 60, 200, 100});
  bridge.OnTouchDown(0, 100, 100);
  bridge.OnTouchUp(0, 100, 100);
  Expect(!bridge.ConsumePendingPlaceTap(pos), "action strip suppresses world input");
}

void TestJoystickAndHeldKeyIsolation()
{
  cutum::UTouchInputBridge bridge;
  bridge.SetJoystickActive(true);
  bridge.SetJoystickVector({0.8f, 0.6f});
  bridge.SetHeldKey(cutum::KeyCode::Key_Space, true);
  bridge.Update();
  Expect(bridge.IsJoystickActive(), "joystick active while jump held");
  Expect(bridge.IsKeyPressed(cutum::KeyCode::Key_W),
         "joystick forward while jump held");

  bridge.SetHeldKey(cutum::KeyCode::Key_Space, false);
  bridge.Update();
  Expect(bridge.IsJoystickActive(), "joystick survives jump release");
  Expect(bridge.IsKeyPressed(cutum::KeyCode::Key_W),
         "joystick movement survives jump release");

  bridge.ResetJoystick();
  bridge.Update();
  Expect(!bridge.IsJoystickActive(), "joystick reset clears active flag");
  Expect(!bridge.IsKeyPressed(cutum::KeyCode::Key_W),
         "joystick reset clears movement");
}

} // namespace

int main()
{
  TestPointerIdNormalization();
  TestJoystickResetOnCancel();
  TestTouchUpOutsideZoneClearsPointer();
  TestMultitouchPointerIsolation();
  TestJoystickAndHeldKeyIsolation();
  TestActionOwnershipAndLayout();
  TestHoldAndCancel();
  TestTapBeforeFrame();
  std::cout << kTestName << ": OK" << std::endl;
  return 0;
}
