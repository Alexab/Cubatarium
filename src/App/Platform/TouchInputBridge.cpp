#include "App/Platform/TouchInputBridge.h"

#include <algorithm>
#include <cmath>

namespace cutum
{

namespace
{

constexpr int kKeyIndex(KeyCode key) { return static_cast<int>(key); }
constexpr float kLookDragThresholdBasePx = 10.f;
constexpr float kPlaceTapSlopBasePx = 36.f;

} // namespace

float UTouchInputBridge::LookDragThresholdPx() const
{
  return kLookDragThresholdBasePx * UiScale;
}

float UTouchInputBridge::PlaceTapSlopPx() const
{
  return std::min(kPlaceTapSlopBasePx * UiScale, 56.f);
}

int UTouchInputBridge::NormalizePointerId(int PointerId) const
{
  if (PointerId < 0)
  {
    return 0;
  }
  if (PointerId >= kMaxPointers)
  {
    return kMaxPointers - 1;
  }
  return PointerId;
}

void UTouchInputBridge::ClearBlockedGameRegions()
{
  for (TouchBlockedRegion &region : BlockedRegions)
  {
    region = TouchBlockedRegion{};
  }
}

void UTouchInputBridge::SetBlockedGameRegion(int index,
                                             const TouchBlockedRegion &region)
{
  if (index < 0 || index >= kMaxBlockedRegions)
  {
    return;
  }
  BlockedRegions[static_cast<size_t>(index)] = region;
}

bool UTouchInputBridge::IsBlockedGameInput(float x, float y) const
{
  if (x < ContentLeft() || x > ContentRight() || y < ContentTop() ||
      y > ContentBottom())
  {
    return true;
  }
  for (const TouchBlockedRegion &region : BlockedRegions)
  {
    if (region.w <= 0 || region.h <= 0)
    {
      continue;
    }
    if (x >= static_cast<float>(region.x) &&
        x < static_cast<float>(region.x + region.w) &&
        y >= static_cast<float>(region.y) &&
        y < static_cast<float>(region.y + region.h))
    {
      return true;
    }
  }
  return false;
}

void UTouchInputBridge::Reset()
{
  std::fill(std::begin(Keys), std::end(Keys), false);
  std::fill(std::begin(PrevKeys), std::end(PrevKeys), false);
  std::fill(std::begin(ManualKeys), std::end(ManualKeys), false);
  std::fill(std::begin(MouseButtons), std::end(MouseButtons), false);
  std::fill(std::begin(PrevMouseButtons), std::end(PrevMouseButtons), false);
  std::fill(std::begin(MouseJustPressed), std::end(MouseJustPressed), false);
  std::fill(std::begin(MouseJustReleased), std::end(MouseJustReleased), false);
  for (PointerState &pointer : Pointers)
  {
    pointer = PointerState{};
  }
  ResetJoystick();
  ResetSprint();
  MouseDelta = {0.f, 0.f};
  PendingPlaceTap = false;
  CameraBaselinePending = false;
  BlockInputCancelPending = false;
  BreakPointer = -1;
}

void UTouchInputBridge::CancelGestures()
{
  Reset();
  BlockInputCancelPending = true;
}

void UTouchInputBridge::CancelBreakPointer()
{
  if (BreakPointer >= 0)
    Pointers[BreakPointer].TapCandidate = false;
  BreakPointer = -1;
  const int left = static_cast<int>(MouseButton::Left);
  MouseButtons[left] = PrevMouseButtons[left] = false;
  MouseJustPressed[left] = MouseJustReleased[left] = false;
  BlockInputCancelPending = true;
}

float UTouchInputBridge::BreakHoldProgress(
    std::chrono::steady_clock::time_point now) const
{
  if (BreakPointer < 0 || IsMovementBlockingBreak())
    return 0.f;
  const float seconds =
      std::chrono::duration<float>(now - Pointers[BreakPointer].DownTime).count();
  return BreakHoldMinSeconds > 0.f
             ? std::clamp(seconds / BreakHoldMinSeconds, 0.f, 1.f)
             : 1.f;
}

bool UTouchInputBridge::ConsumeBlockInputCancel()
{
  if (!BlockInputCancelPending)
  {
    return false;
  }
  BlockInputCancelPending = false;
  return true;
}

void UTouchInputBridge::ResetJoystick()
{
  Joystick = {0.f, 0.f};
  JoystickActive = false;
}

void UTouchInputBridge::ToggleSprint()
{
  SprintActive = !SprintActive;
}

void UTouchInputBridge::SetSprintActive(bool active)
{
  SprintActive = active;
}

void UTouchInputBridge::SetJoystickActive(bool Active)
{
  if (Active && !JoystickActive)
  {
    CancelBreakPointer();
  }
  JoystickActive = Active;
}

bool UTouchInputBridge::IsMovementBlockingBreak() const
{
  if (!JoystickActive)
  {
    return false;
  }
  return glm::length(Joystick) > 0.15f;
}

void UTouchInputBridge::AddLookDelta(float dx, float dy)
{
  MouseDelta += glm::vec2(dx, dy);
}

void UTouchInputBridge::RequestCameraBaseline(float x, float y)
{
  QueueCameraBaseline(x, y);
}

void UTouchInputBridge::QueueCameraBaseline(float x, float y)
{
  CameraBaselinePos = {x, y};
  CameraBaselinePending = true;
}

bool UTouchInputBridge::ConsumeCameraBaseline(float &outX, float &outY)
{
  if (!CameraBaselinePending)
  {
    return false;
  }
  outX = CameraBaselinePos.x;
  outY = CameraBaselinePos.y;
  CameraBaselinePending = false;
  return true;
}

bool UTouchInputBridge::ConsumePendingPlaceTap(glm::vec2 &outPos)
{
  if (!PendingPlaceTap)
  {
    return false;
  }
  outPos = PendingPlacePos;
  PendingPlaceTap = false;
  return true;
}

void UTouchInputBridge::QueuePlaceTap(float x, float y)
{
  if (BreakPointer >= 0)
    return;
  PendingPlaceTap = true;
  PendingPlacePos = {x, y};
}

void UTouchInputBridge::OnTouchDown(int PointerId, float x, float y,
                                    bool gameInput)
{
  const int Id = NormalizePointerId(PointerId);
  PointerState &pointer = Pointers[Id];
  if (Id == BreakPointer)
    CancelBreakPointer();
  pointer = PointerState{};
  pointer.Active = true;
  pointer.GamePointer = gameInput;
  pointer.StartPos = {x, y};
  pointer.LastLookPos = {x, y};
  pointer.DownTime = std::chrono::steady_clock::now();
  MousePosition = {x, y};

  if (!gameInput || IsBlockedGameInput(x, y))
  {
    return;
  }

  if (IsInLookZone(x))
  {
    pointer.LookZoneTouch = true;
    pointer.LastLookPos = {x, y};
    QueueCameraBaseline(x, y);
    return;
  }

  if (BreakPointer >= 0 || IsMovementBlockingBreak())
    return;
  BreakPointer = Id;
  pointer.TapCandidate = true;
  MouseButtons[static_cast<int>(MouseButton::Left)] = true;
  MouseJustPressed[static_cast<int>(MouseButton::Left)] = true;
}

void UTouchInputBridge::OnTouchMove(int PointerId, float x, float y,
                                    bool allowLook)
{
  const int Id = NormalizePointerId(PointerId);
  PointerState &pointer = Pointers[Id];
  if (!pointer.Active || !pointer.GamePointer)
  {
    MousePosition = {x, y};
    return;
  }

  const glm::vec2 pos{x, y};
  const float dragDistance = glm::length(pos - pointer.StartPos);

  if (BreakPointer == Id && dragDistance >= PlaceTapSlopPx())
    CancelBreakPointer();

  if (pointer.LookZoneTouch && !pointer.LookDrag &&
      dragDistance > LookDragThresholdPx())
  {
    pointer.LookDrag = true;
    QueueCameraBaseline(x, y);
  }

  if (allowLook && pointer.LookDrag)
  {
    MouseDelta +=
        glm::vec2(x - pointer.LastLookPos.x, y - pointer.LastLookPos.y);
    pointer.LastLookPos = {x, y};
  }

  MousePosition = {x, y};
}

void UTouchInputBridge::OnTouchUp(int PointerId, float x, float y,
                                  bool cancelled)
{
  const int Id = NormalizePointerId(PointerId);
  PointerState &pointer = Pointers[Id];
  MousePosition = {x, y};

  const bool owner = Id == BreakPointer;
  const bool valid = !cancelled && pointer.Active && pointer.GamePointer &&
                     !pointer.LookDrag && !IsBlockedGameInput(x, y) &&
                     glm::length(glm::vec2(x, y) - pointer.StartPos) < PlaceTapSlopPx();
  const float seconds = std::chrono::duration<float>(
      std::chrono::steady_clock::now() - pointer.DownTime).count();
  if (owner)
  {
    if (!valid || seconds < BreakHoldMinSeconds)
    {
      // A quick tap can arrive entirely between frames. Never replay its
      // press/release as a second block action after OnQuickTap.
      CancelBreakPointer();
      if (valid && IsPlaceTap(seconds))
        QueuePlaceTap(x, y);
    }
    else
    {
      BreakPointer = -1;
      const int left = static_cast<int>(MouseButton::Left);
      MouseButtons[left] = false;
      MouseJustReleased[left] = true;
    }
  }
  else if (BreakPointer < 0 && pointer.LookZoneTouch && valid && IsPlaceTap(seconds))
    QueuePlaceTap(x, y);

  pointer = PointerState{};
}

void UTouchInputBridge::Update()
{
  std::copy(std::begin(Keys), std::end(Keys), std::begin(PrevKeys));
  std::copy(std::begin(MouseButtons), std::end(MouseButtons),
            std::begin(PrevMouseButtons));
  std::fill(std::begin(MouseJustPressed), std::end(MouseJustPressed), false);
  std::fill(std::begin(MouseJustReleased), std::end(MouseJustReleased), false);
  ApplyJoystickToKeys();
}

void UTouchInputBridge::ApplyJoystickToKeys()
{
  const bool joyForward = JoystickActive && Joystick.y > 0.25f;
  const bool joyBack = JoystickActive && Joystick.y < -0.25f;
  const bool joyLeft = JoystickActive && Joystick.x < -0.25f;
  const bool joyRight = JoystickActive && Joystick.x > 0.25f;

  Keys[kKeyIndex(KeyCode::Key_W)] =
      ManualKeys[kKeyIndex(KeyCode::Key_W)] || joyForward;
  Keys[kKeyIndex(KeyCode::Key_S)] =
      ManualKeys[kKeyIndex(KeyCode::Key_S)] || joyBack;
  Keys[kKeyIndex(KeyCode::Key_A)] =
      ManualKeys[kKeyIndex(KeyCode::Key_A)] || joyLeft;
  Keys[kKeyIndex(KeyCode::Key_D)] =
      ManualKeys[kKeyIndex(KeyCode::Key_D)] || joyRight;
  Keys[kKeyIndex(KeyCode::Key_Space)] =
      ManualKeys[kKeyIndex(KeyCode::Key_Space)];
  Keys[kKeyIndex(KeyCode::Key_Shift)] =
      ManualKeys[kKeyIndex(KeyCode::Key_Shift)];
}

void UTouchInputBridge::SetHeldKey(KeyCode key, bool Pressed)
{
  const int idx = kKeyIndex(key);
  if (idx < 0 || idx >= 512)
  {
    return;
  }
  ManualKeys[idx] = Pressed;
  ApplyJoystickToKeys();
}

glm::vec2 UTouchInputBridge::ConsumeMouseDelta()
{
  const glm::vec2 delta = MouseDelta;
  MouseDelta = {0.f, 0.f};
  return delta;
}

bool UTouchInputBridge::IsMouseButtonJustReleased(MouseButton Button) const
{
  const int idx = static_cast<int>(Button);
  if (idx >= 0 && idx < 8 && MouseJustReleased[idx])
  {
    return true;
  }
  return idx >= 0 && idx < 8 && !MouseButtons[idx] && PrevMouseButtons[idx];
}

bool UTouchInputBridge::IsKeyPressed(KeyCode key) const
{
  const int idx = kKeyIndex(key);
  if (idx < 0 || idx >= 512)
  {
    return false;
  }
  return Keys[idx];
}

bool UTouchInputBridge::IsMouseButtonPressed(MouseButton Button) const
{
  const int idx = static_cast<int>(Button);
  return idx >= 0 && idx < 8 && MouseButtons[idx];
}

bool UTouchInputBridge::IsMouseButtonJustPressed(MouseButton Button) const
{
  const int idx = static_cast<int>(Button);
  return idx >= 0 && idx < 8 && MouseJustPressed[idx];
}

} // namespace cutum
