#include "Gui/Widgets/GuiTouchControls.h"

#include "App/Input/InputRouter.h"
#include "App/Platform/InputManager.h"
#include "Gui/Widgets/TouchActionLayout.h"
#include "App/Platform/TouchInputBridge.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Core/GuiScale.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Core/GuiTypes.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiPanel.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <glm/glm.hpp>
#include <vector>

namespace cutum
{

namespace
{

constexpr int kTouchControlsZOrder = 100;

class UTouchControlPanel : public UGuiPanel
{
public:
  UTouchControlPanel(const GuiTheme *theme, UTouchInputBridge *bridge)
      : UGuiPanel(theme), Bridge(bridge) {}

  void Draw(IUGuiRenderer &renderer) override
  {
    UGuiPanel::Draw(renderer);
    const float progress = Bridge->BreakHoldProgress();
    if (!Visible || progress <= 0.f)
      return;
    const int width = std::clamp(Bounds.W / 12, 48, 144);
    GuiRect bar{Bounds.X + (Bounds.W - width) / 2,
                Bounds.Y + Bounds.H / 2 + width / 3, width, std::max(5, width / 12)};
    renderer.DrawFilledRect(bar, {0.05f, 0.06f, 0.08f, .9f});
    bar = bar.Inset(1);
    bar.W = std::max(1, static_cast<int>(bar.W * progress));
    renderer.DrawFilledRect(bar, {0.45f, .94f, .72f, 1.f});
  }

  UGuiWidget *HitTest(int x, int y) override
  {
    if (!Visible)
    {
      return nullptr;
    }
    std::vector<UGuiWidget *> sorted;
    sorted.reserve(Children.size());
    for (auto &child : Children)
    {
      sorted.push_back(child.get());
    }
    std::sort(sorted.begin(), sorted.end(),
              [](const UGuiWidget *a, const UGuiWidget *b)
              { return a->GetZOrder() > b->GetZOrder(); });
    for (UGuiWidget *child : sorted)
    {
      if (UGuiWidget *hit = child->HitTest(x, y))
      {
        return hit;
      }
    }
    return nullptr;
  }

private:
  UTouchInputBridge *Bridge;
};

class UTouchThrowButton : public UGuiButton
{
public:
  UTouchThrowButton(const GuiTheme *theme, std::function<void(PlayerItemAction)> act)
      : UGuiButton(theme, "Throw"), Act(std::move(act)) {}

  bool OnMouseDown(const GuiMouseEvent &event) override
  {
    if (!Act || !Enabled || !Visible || !Bounds.Contains(event.X, event.Y) ||
        event.Button != GuiMouseButton::Left || !Press.Begin(event.PointerId))
      return false;
    UGuiButton::OnMouseDown(event);
    Act(PlayerItemAction::BeginThrow);
    return true;
  }

  bool OnMouseMove(const GuiMouseEvent &event) override
  {
    if (!Press.Owns(event.PointerId))
      return false;
    if (!Bounds.Contains(event.X, event.Y))
      ForceRelease();
    return true;
  }

  bool OnMouseUp(const GuiMouseEvent &event) override
  {
    if (!Press.Owns(event.PointerId))
      return false;
    Press.Cancel();
    ClearPressState();
    Act(Enabled && Visible && Bounds.Contains(event.X, event.Y)
            ? PlayerItemAction::ReleaseThrow : PlayerItemAction::CancelThrow);
    return true;
  }

  void ForceRelease()
  {
    ClearPressState();
    if (Press.Cancel())
      Act(PlayerItemAction::CancelThrow);
  }

private:
  TouchPress Press;
  std::function<void(PlayerItemAction)> Act;
};

class UTouchHoldButton : public UGuiButton
{
public:
  UTouchHoldButton(const GuiTheme *theme, std::string label, KeyCode key,
                   UTouchInputBridge *bridge,
                   std::function<void()> onPress = nullptr)
      : UGuiButton(theme, std::move(label)), key_(key), Bridge(bridge),
        onPress_(std::move(onPress))
  {
  }

  bool OnMouseDown(const GuiMouseEvent &event) override
  {
    if (held_ || !UGuiButton::OnMouseDown(event))
    {
      return false;
    }
    capturePointerId_ = event.PointerId;
    if (onPress_)
    {
      onPress_();
    }
    held_ = true;
    if (Bridge)
    {
      Bridge->SetHeldKey(key_, true);
    }
    return true;
  }

  bool OnMouseUp(const GuiMouseEvent &event) override
  {
    if (!held_ || !GuiPointerMatches(event.PointerId, capturePointerId_))
    {
      return false;
    }
    const bool handled = UGuiButton::OnMouseUp(event);
    if (Bridge)
    {
      Bridge->SetHeldKey(key_, false);
    }
    held_ = false;
    capturePointerId_ = -1;
    return handled;
  }

  void ForceRelease()
  {
    ClearPressState();
    held_ = false;
    capturePointerId_ = -1;
    if (Bridge)
    {
      Bridge->SetHeldKey(key_, false);
    }
  }

private:
  KeyCode key_;
  UTouchInputBridge *Bridge;
  std::function<void()> onPress_;
  bool held_{false};
  int capturePointerId_{-1};
};

class UTouchToggleButton : public UGuiButton
{
public:
  UTouchToggleButton(const GuiTheme *theme, std::string label,
                     UTouchInputBridge *bridge)
      : UGuiButton(theme, std::move(label)), Bridge(bridge)
  {
  }

  bool OnMouseDown(const GuiMouseEvent &event) override
  {
    if (!UGuiButton::OnMouseDown(event))
    {
      return false;
    }
    toggled_ = !toggled_;
    if (Bridge)
    {
      Bridge->SetSprintActive(toggled_);
    }
    return true;
  }

  void ForceRelease()
  {
    ClearPressState();
    toggled_ = false;
    if (Bridge)
    {
      Bridge->SetSprintActive(false);
    }
  }

private:
  UTouchInputBridge *Bridge;
  bool toggled_{false};
};

class UTouchVirtualJoystick : public UGuiWidget
{
public:
  UTouchVirtualJoystick(const GuiTheme *theme, UTouchInputBridge *bridge)
      : Theme(theme), Bridge(bridge)
  {
  }

  bool IsActive() const { return active_; }

  bool OwnsPointer(int pointer_id) const
  {
    return active_ && GuiPointerMatches(pointer_id, capturePointerId_);
  }

  void ForceRelease()
  {
    active_ = false;
    capturePointerId_ = -1;
    knobOffset_ = {0.f, 0.f};
    if (Bridge)
    {
      Bridge->SetJoystickVector({0.f, 0.f});
      Bridge->SetJoystickActive(false);
    }
  }

  void ResyncPointer(int x, int y)
  {
    if (active_)
    {
      UpdateStick(x, y);
    }
  }

  bool OnCapturedMove(int PointerId, int x, int y)
  {
    if (!active_ || !GuiPointerMatches(PointerId, capturePointerId_))
    {
      return false;
    }
    UpdateStick(x, y);
    return true;
  }

  void Draw(IUGuiRenderer &renderer) override
  {
    if (!Visible || !Theme)
    {
      return;
    }
    renderer.DrawFilledRect(Bounds, {0.12f, 0.12f, 0.14f, 0.45f});
    renderer.DrawBorderRect(Bounds, {1.f, 1.f, 1.f, 0.35f},
                            Theme->BorderThickness);
    renderer.DrawFilledRect(ComputeKnobRect(), {0.92f, 0.92f, 0.95f, 0.85f});
    renderer.DrawBorderRect(ComputeKnobRect(), {1.f, 1.f, 1.f, 0.5f}, 1);
  }

  bool OnMouseDown(const GuiMouseEvent &event) override
  {
    if (!Enabled || !Visible || !Bounds.Contains(event.X, event.Y) ||
        event.Button != GuiMouseButton::Left)
    {
      return false;
    }
    active_ = true;
    capturePointerId_ = event.PointerId;
    if (Bridge)
    {
      Bridge->SetJoystickActive(true);
      Bridge->RequestCameraBaseline(static_cast<float>(event.X),
                                    static_cast<float>(event.Y));
    }
    UpdateStick(event.X, event.Y);
    return true;
  }

  bool OnMouseMove(const GuiMouseEvent &event) override
  {
    if (!active_ || !GuiPointerMatches(event.PointerId, capturePointerId_))
    {
      return false;
    }
    UpdateStick(event.X, event.Y);
    return true;
  }

  bool OnMouseUp(const GuiMouseEvent &event) override
  {
    if (!active_ || !GuiPointerMatches(event.PointerId, capturePointerId_))
    {
      return false;
    }
    ForceRelease();
    capturePointerId_ = -1;
    return event.Button == GuiMouseButton::Left;
  }

private:
  void UpdateStick(int x, int y)
  {
    const float centerX = static_cast<float>(Bounds.X + Bounds.W / 2);
    const float centerY = static_cast<float>(Bounds.Y + Bounds.H / 2);
    float dx = static_cast<float>(x) - centerX;
    float dy = centerY - static_cast<float>(y);
    const float maxRadius = static_cast<float>(Bounds.W) * 0.38f;
    const float length = std::sqrt(dx * dx + dy * dy);
    if (length > maxRadius && length > 0.f)
    {
      dx = dx / length * maxRadius;
      dy = dy / length * maxRadius;
    }
    knobOffset_ = {dx, -dy};
    if (Bridge)
    {
      const glm::vec2 normalized =
          maxRadius > 0.f ? glm::vec2(dx / maxRadius, dy / maxRadius)
                          : glm::vec2{0.f, 0.f};
      Bridge->SetJoystickVector(normalized);
    }
  }

  GuiRect ComputeKnobRect() const
  {
    const int knobSize = std::max(28, Bounds.W / 3);
    const float centerX =
        static_cast<float>(Bounds.X + Bounds.W / 2) + knobOffset_.x;
    const float centerY =
        static_cast<float>(Bounds.Y + Bounds.H / 2) + knobOffset_.y;
    return {static_cast<int>(centerX - knobSize / 2),
            static_cast<int>(centerY - knobSize / 2), knobSize, knobSize};
  }

  const GuiTheme *Theme{nullptr};
  UTouchInputBridge *Bridge{nullptr};
  glm::vec2 knobOffset_{0.f, 0.f};
  bool active_{false};
  int capturePointerId_{-1};
};

class UTouchLookPad : public UGuiWidget
{
public:
  void ForceRelease()
  {
    active_ = false;
    Dragged = false;
    capturePointerId_ = -1;
  }

  UTouchLookPad(const GuiTheme *theme, const float *uiScale,
                UTouchInputBridge *bridge)
      : Theme(theme), UiScale(uiScale), Bridge(bridge)
  {
  }

  UGuiWidget *HitTest(int x, int y) override
  {
    if (!Visible || !Enabled || !Bounds.Contains(x, y))
    {
      return nullptr;
    }
    return this;
  }

  bool OnCapturedMove(int PointerId, int x, int y)
  {
    if (!active_ || !GuiPointerMatches(PointerId, capturePointerId_))
    {
      return false;
    }
    return OnLookMove(x, y);
  }

  void Draw(IUGuiRenderer &renderer) override
  {
    if (!Visible || !Theme)
    {
      return;
    }
    const float scale = UiScale ? *UiScale : 1.f;
    renderer.DrawFilledRect(Bounds, {0.10f, 0.12f, 0.16f, 0.35f});
    renderer.DrawBorderRect(Bounds, {1.f, 1.f, 1.f, 0.28f},
                            Theme->BorderThickness);
    GuiRect labelRect = Bounds;
    labelRect.Y += Bounds.H / 2 - ScalePx(12, scale);
    labelRect.H = ScalePx(24, scale);
    renderer.DrawTextCenteredInRect(labelRect, "Drag look · Tap place",
                                    {0.92f, 0.92f, 0.95f});
  }

  bool OnMouseDown(const GuiMouseEvent &event) override
  {
    if (!Enabled || !Visible || !Bounds.Contains(event.X, event.Y) ||
        event.Button != GuiMouseButton::Left)
    {
      return false;
    }
    active_ = true;
    capturePointerId_ = event.PointerId;
    Dragged = false;
    startX_ = event.X;
    startY_ = event.Y;
    lastX_ = event.X;
    lastY_ = event.Y;
    downTime_ = std::chrono::steady_clock::now();
    if (Bridge)
    {
      Bridge->RequestCameraBaseline(static_cast<float>(event.X),
                                    static_cast<float>(event.Y));
    }
    return true;
  }

  bool OnMouseMove(const GuiMouseEvent &event) override
  {
    if (!active_ || !GuiPointerMatches(event.PointerId, capturePointerId_))
    {
      return false;
    }
    return OnLookMove(event.X, event.Y);
  }

  bool OnMouseUp(const GuiMouseEvent &event) override
  {
    if (!active_ || !GuiPointerMatches(event.PointerId, capturePointerId_))
    {
      return false;
    }
    if (Bridge && !Dragged)
    {
      const float holdSeconds =
          std::chrono::duration<float>(std::chrono::steady_clock::now() -
                                       downTime_)
              .count();
      const float dragDistance = std::sqrt(
          static_cast<float>((event.X - startX_) * (event.X - startX_) +
                             (event.Y - startY_) * (event.Y - startY_)));
      const float slop = UiScale ? std::min(36.f * *UiScale, 56.f) : 36.f;
      if (dragDistance < slop && Bridge->IsPlaceTap(holdSeconds))
      {
        Bridge->QueuePlaceTap(static_cast<float>(event.X),
                              static_cast<float>(event.Y));
      }
    }
    active_ = false;
    Dragged = false;
    capturePointerId_ = -1;
    return true;
  }

private:
  bool OnLookMove(int x, int y)
  {
    if (!active_ || !Bridge)
    {
      return false;
    }
    const float dx = static_cast<float>(x - lastX_);
    const float dy = static_cast<float>(y - lastY_);
    const float dragDistance = std::sqrt(static_cast<float>(
        (x - startX_) * (x - startX_) + (y - startY_) * (y - startY_)));
    const float threshold = UiScale ? 10.f * *UiScale : 10.f;
    if (!Dragged && dragDistance > threshold)
    {
      Dragged = true;
      Bridge->RequestCameraBaseline(static_cast<float>(x),
                                    static_cast<float>(y));
    }
    if (Dragged)
    {
      Bridge->AddLookDelta(dx, dy);
    }
    lastX_ = x;
    lastY_ = y;
    return true;
  }

  const GuiTheme *Theme{nullptr};
  const float *UiScale{nullptr};
  UTouchInputBridge *Bridge{nullptr};
  int startX_{0};
  int startY_{0};
  int lastX_{0};
  int lastY_{0};
  bool active_{false};
  bool Dragged{false};
  int capturePointerId_{-1};
  std::chrono::steady_clock::time_point downTime_{};
};

} // namespace

UGuiTouchControls::UGuiTouchControls(const GuiTheme *theme,
                                     UTouchInputBridge *bridge,
                                     std::function<void()> onMenu,
                                     std::function<void()> onInventory,
                                     std::function<void()> onConsole,
                                     std::function<void()> onJumpPress,
                                     TouchIsoControlCallbacks isoCallbacks)
    : Theme(theme), Bridge(bridge), OnMenu(std::move(onMenu)),
      OnInventory(std::move(onInventory)), OnConsole(std::move(onConsole)),
      OnJumpPress(std::move(onJumpPress)),
      IsoCallbacks(std::move(isoCallbacks))
{
}

UGuiTouchControls::~UGuiTouchControls() = default;

void UGuiTouchControls::Build(UGuiPanel *parent)
{
  if (!parent || !Theme || !Bridge)
  {
    return;
  }
  auto panel = std::make_unique<UTouchControlPanel>(Theme, Bridge);
  panel->SetDrawBackground(false);
  panel->SetZOrder(kTouchControlsZOrder);
  Root = panel.get();
  parent->AddChild(std::move(panel));

  auto joystick = std::make_unique<UTouchVirtualJoystick>(Theme, Bridge);
  auto *joystickWidget = joystick.get();
  JoystickWidget = joystickWidget;
  Root->AddChild(std::move(joystick));

  auto Jump = std::make_unique<UTouchHoldButton>(Theme, "Hold Jump",
                                                 KeyCode::Key_Space, Bridge,
                                                 [this]()
                                                 {
                                                   if (OnJumpPress)
                                                   {
                                                     OnJumpPress();
                                                   }
                                                 });
  auto *jumpWidget = Jump.get();
  Jump->SetZOrder(kTouchControlsZOrder + 2);
  JumpButton = jumpWidget;
  Root->AddChild(std::move(Jump));

  auto Sneak = std::make_unique<UTouchHoldButton>(Theme, "Hold Sneak",
                                                  KeyCode::Key_Shift, Bridge);
  auto *sneakWidget = Sneak.get();
  Sneak->SetZOrder(kTouchControlsZOrder + 2);
  SneakButton = sneakWidget;
  Root->AddChild(std::move(Sneak));

  auto Sprint = std::make_unique<UTouchToggleButton>(Theme, "Tap Sprint", Bridge);
  auto *sprintWidget = Sprint.get();
  Sprint->SetZOrder(kTouchControlsZOrder + 2);
  SprintButton = sprintWidget;
  Root->AddChild(std::move(Sprint));

  auto inventory = std::make_unique<UGuiButton>(Theme, "Tap Inv");
  inventory->SetOnClick(
      [this]()
      {
        if (OnInventory)
        {
          OnInventory();
        }
      });
  InventoryButton = inventory.get();
  Root->AddChild(std::move(inventory));

  auto menu = std::make_unique<UGuiButton>(Theme, "Menu");
  menu->SetOnClick(
      [this]()
      {
        if (OnMenu)
        {
          OnMenu();
        }
      });
  MenuButton = menu.get();
  Root->AddChild(std::move(menu));

  auto console = std::make_unique<UGuiButton>(Theme, "Cmd");
  console->SetOnClick(
      [this]()
      {
        if (OnConsole)
        {
          OnConsole();
        }
      });
  ConsoleButton = console.get();
  Root->AddChild(std::move(console));

  auto lookPad = std::make_unique<UTouchLookPad>(Theme, &UiScale, Bridge);
  lookPad->SetZOrder(kTouchControlsZOrder + 1);
  LookPad = lookPad.get();
  Root->AddChild(std::move(lookPad));

  auto makeButton = [this](const char *label, std::function<void()> onClick)
  {
    auto button = std::make_unique<UGuiButton>(Theme, label);
    button->SetOnClick(std::move(onClick));
    button->SetZOrder(kTouchControlsZOrder + 2);
    button->SetVisible(false);
    UGuiWidget *raw = button.get();
    Root->AddChild(std::move(button));
    return raw;
  };
  IsoSnapLeftButton = makeButton("Q", [this]()
                                    {
                                      if (IsoCallbacks.SnapYaw)
                                      {
                                        IsoCallbacks.SnapYaw(-1);
                                      }
                                    });
  IsoSnapRightButton = makeButton("E", [this]()
                                     {
                                       if (IsoCallbacks.SnapYaw)
                                       {
                                         IsoCallbacks.SnapYaw(1);
                                       }
                                     });
  IsoZoomInButton = makeButton("+", [this]()
                                  {
                                    if (IsoCallbacks.Zoom)
                                    {
                                      IsoCallbacks.Zoom(1.0f);
                                    }
                                  });
  IsoZoomOutButton = makeButton("-", [this]()
                                   {
                                     if (IsoCallbacks.Zoom)
                                     {
                                       IsoCallbacks.Zoom(-1.0f);
                                     }
                                   });
  IsoCycleViewButton = makeButton("Cam", [this]()
                                     {
                                       if (IsoCallbacks.CycleView)
                                       {
                                         IsoCallbacks.CycleView();
                                       }
                                     });

  GrabButton = makeButton("Grab", [this]()
  {
    if (IsoCallbacks.ItemAction)
      IsoCallbacks.ItemAction(PlayerItemAction::Grab);
  });
  DropButton = makeButton("Drop", [this]()
  {
    if (IsoCallbacks.ItemAction)
      IsoCallbacks.ItemAction(PlayerItemAction::DropOne);
  });
  auto charge = std::make_unique<UTouchThrowButton>(Theme, IsoCallbacks.ItemAction);
  auto *throwWidget = charge.get();
  ThrowButton = throwWidget;
  ThrowButton->SetZOrder(kTouchControlsZOrder + 2);
  Root->AddChild(std::move(charge));

  OnRouteCapturedMove =
      [joystickWidget, lookPad = LookPad](int PointerId, int x, int y)
  {
    if (static_cast<UTouchVirtualJoystick *>(joystickWidget)
            ->OnCapturedMove(PointerId, x, y))
    {
      return true;
    }
    if (lookPad)
    {
      return static_cast<UTouchLookPad *>(lookPad)->OnCapturedMove(PointerId, x,
                                                                   y);
    }
    return false;
  };
  OnReleaseJoystickCapture = [joystickWidget]()
  { joystickWidget->ForceRelease(); };
  OnReleaseHoldButtons = [jumpWidget, sneakWidget, sprintWidget, throwWidget]()
  {
    jumpWidget->ForceRelease();
    sneakWidget->ForceRelease();
    sprintWidget->ForceRelease();
    throwWidget->ForceRelease();
  };
  OnReleaseAllCaptures = [this, joystickWidget]()
  {
    joystickWidget->ForceRelease();
    static_cast<UTouchLookPad *>(LookPad)->ForceRelease();
    OnReleaseHoldButtons();
    for (const auto &child : Root->GetChildren())
      if (auto *button = dynamic_cast<UGuiButton *>(child.get()))
        button->ClearPressState();
  };
}

bool UGuiTouchControls::RouteCapturedMove(int PointerId, int x, int y)
{
  return OnRouteCapturedMove ? OnRouteCapturedMove(PointerId, x, y) : false;
}

void UGuiTouchControls::ReleaseJoystickCapture()
{
  if (OnReleaseJoystickCapture)
  {
    OnReleaseJoystickCapture();
  }
  if (Bridge)
  {
    Bridge->ResetJoystick();
  }
}

void UGuiTouchControls::ReleaseJoystickCaptureForPointer(int pointer_id)
{
  auto *joystick = dynamic_cast<UTouchVirtualJoystick *>(JoystickWidget);
  if (!joystick || !joystick->OwnsPointer(pointer_id))
  {
    return;
  }
  if (OnReleaseJoystickCapture)
  {
    OnReleaseJoystickCapture();
  }
  if (Bridge)
  {
    Bridge->ResetJoystick();
  }
}

void UGuiTouchControls::ReleaseAllCaptures()
{
  if (OnReleaseAllCaptures)
  {
    OnReleaseAllCaptures();
  }
  if (Bridge)
  {
    Bridge->ResetJoystick();
  }
}

void UGuiTouchControls::ResyncActiveJoystick()
{
  if (!JoystickWidget || !Bridge)
  {
    return;
  }
  if (auto *joystick = dynamic_cast<UTouchVirtualJoystick *>(JoystickWidget))
  {
    if (joystick->IsActive())
    {
      const glm::vec2 pos = Bridge->GetMousePosition();
      joystick->ResyncPointer(static_cast<int>(pos.x), static_cast<int>(pos.y));
    }
  }
}

} // namespace cutum
