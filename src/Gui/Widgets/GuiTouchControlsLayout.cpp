#include "Gui/Widgets/GuiTouchControls.h"

#include "App/Platform/TouchInputBridge.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiWidget.h"
#include "Gui/Widgets/TouchActionLayout.h"

#include <algorithm>
#include <cmath>

namespace cutum
{

bool UGuiTouchControls::HitTestTopRightReserved(int x, int y) const
{
  if (TopRightReservedRect.W <= 0 || TopRightReservedRect.H <= 0)
  {
    return false;
  }
  const GuiRect screenRect{
      TopRightScreenOffsetX + TopRightReservedRect.X,
      TopRightScreenOffsetY + TopRightReservedRect.Y, TopRightReservedRect.W,
      TopRightReservedRect.H};
  return screenRect.Contains(x, y);
}

GuiRect UGuiTouchControls::GetTopRightReservedRect() const
{
  return {TopRightScreenOffsetX + TopRightReservedRect.X,
          TopRightScreenOffsetY + TopRightReservedRect.Y,
          TopRightReservedRect.W, TopRightReservedRect.H};
}

void UGuiTouchControls::RenderOverlay(IUGuiRenderer &renderer)
{
  if (Root)
  {
    Root->Draw(renderer);
  }
}

void UGuiTouchControls::InvalidateLayout() { LastLayoutWidth = -1; }

bool UGuiTouchControls::IsoControlsEnabled() const
{
  return IsoCallbacks.IsActive && IsoCallbacks.IsActive();
}

void UGuiTouchControls::Layout(int width, int height, int offsetX, int offsetY)
{
  if (!Root || !Theme)
  {
    return;
  }
  const float ui_scale = static_cast<float>(Theme->TouchButtonSize) / 64.f;
  const bool iso_enabled = IsoControlsEnabled();
  if (width == LastLayoutWidth && height == LastLayoutHeight &&
      offsetX == LastLayoutOffsetX && offsetY == LastLayoutOffsetY &&
      std::fabs(ui_scale - LastLayoutUiScale) < 0.01f &&
      iso_enabled == LastIsoEnabled)
  {
    return;
  }
  const bool hadLayout = LastLayoutWidth >= 0;
  LastLayoutWidth = width;
  LastLayoutHeight = height;
  LastLayoutOffsetX = offsetX;
  LastLayoutOffsetY = offsetY;
  LastLayoutUiScale = ui_scale;
  LastIsoEnabled = iso_enabled;
  if (hadLayout && OnReleaseHoldButtons)
  {
    OnReleaseHoldButtons();
  }

  UiScale = ui_scale;
  Root->SetBounds({0, 0, width, height});

  const auto layout = MakeTouchActionLayout(
      width, height, Theme->TouchButtonSize,
      std::max(Theme->Padding * 3, Theme->TouchMargin), Theme->TouchButtonGap,
      Theme->TouchControlLift, Theme->TouchJoystickSize,
      Theme->TouchTopRightStackOffset);
  const int buttonSize = layout.Size;
  const int margin = layout.Margin;
  const int joystickSize = layout.Stick;
  const int buttonGap = layout.Gap;
  const int controlLift = layout.Lift;

  const int bottomRowY = height - buttonSize - margin;
  const int joystickY = bottomRowY - joystickSize - controlLift;
  const int leftMargin = margin;
  const int joystickX = leftMargin + buttonSize;
  const int leftControlsW = joystickX + joystickSize + margin;
  const int leftControlsTop = std::max(0, joystickY - controlLift);
  const int leftControlsH = std::max(1, height - leftControlsTop);
  const int rightColX = width - margin - buttonSize;
  const int jumpX = rightColX - buttonSize - buttonGap;
  const int sprintX = jumpX - buttonSize - buttonGap;
  const int topRightY = layout.Top;
  const int topRightStackH = buttonSize * 3 + buttonGap * 2 + margin;
  if (JoystickWidget)
  {
    JoystickWidget->SetBounds(
        {joystickX, joystickY, joystickSize, joystickSize});
  }
  if (JumpButton)
  {
    JumpButton->SetBounds({jumpX, bottomRowY, buttonSize, buttonSize});
  }
  if (SprintButton)
  {
    SprintButton->SetBounds({sprintX, bottomRowY, buttonSize, buttonSize});
  }
  if (SneakButton)
  {
    SneakButton->SetBounds({rightColX, bottomRowY, buttonSize, buttonSize});
  }
  if (MenuButton)
  {
    MenuButton->SetBounds(
        {width - buttonSize - margin, topRightY, buttonSize, buttonSize});
  }
  if (InventoryButton)
  {
    InventoryButton->SetBounds({width - buttonSize - margin,
                                topRightY + buttonSize + buttonGap, buttonSize,
                                buttonSize});
  }
  if (ConsoleButton)
  {
    ConsoleButton->SetBounds({width - buttonSize - margin,
                              topRightY + (buttonSize + buttonGap) * 2,
                              buttonSize, buttonSize});
  }

  auto placeIso = [&](UGuiWidget *widget, int x, int y)
  {
    if (!widget)
    {
      return;
    }
    widget->SetVisible(iso_enabled);
    if (iso_enabled)
    {
      widget->SetBounds({x, y, buttonSize, buttonSize});
    }
  };
  const int isoRowY = std::max(margin, joystickY - buttonSize - buttonGap);
  placeIso(IsoSnapLeftButton, leftMargin, isoRowY);
  placeIso(IsoSnapRightButton, leftMargin + buttonSize + buttonGap, isoRowY);
  placeIso(IsoZoomOutButton, leftMargin + (buttonSize + buttonGap) * 2,
           isoRowY);
  placeIso(IsoZoomInButton, leftMargin + (buttonSize + buttonGap) * 3, isoRowY);
  UGuiWidget *actions[] = {IsoCycleViewButton, GrabButton, ThrowButton,
                           DropButton};
  for (int i = 0; i < 4; ++i)
  {
    actions[i]->SetVisible(true);
    actions[i]->SetBounds(layout.Items[i]);
  }

  TopRightScreenOffsetX = offsetX;
  TopRightScreenOffsetY = offsetY;
  TopRightReservedRect = {width - buttonSize - margin - margin / 2,
                          topRightY - margin / 2, buttonSize + margin * 2,
                          buttonSize * 3 + buttonGap * 2 + margin};

  if (LookPad)
  {
    const int lookSize = std::max(joystickSize, buttonSize * 2 + buttonGap);
    const int lookX = width - margin - lookSize - buttonSize;
    const int lookBottomMax = bottomRowY - buttonGap;
    const int lookY =
        std::max(controlLift, lookBottomMax - lookSize - controlLift);
    LookPad->SetBounds({lookX, lookY, lookSize, lookSize});
  }

  if (Bridge)
  {
    Bridge->ClearBlockedGameRegions();
    Bridge->SetBlockedGameRegion(
        4, {offsetX + layout.Items.front().X, offsetY + layout.Top,
            buttonSize * 4 + buttonGap * 3, buttonSize});
    Bridge->SetBlockedGameRegion(0, {offsetX + leftMargin,
                                     offsetY + leftControlsTop, leftControlsW,
                                     leftControlsH});
    Bridge->SetBlockedGameRegion(
        1, {offsetX + std::max(0, width - buttonSize - margin * 2),
            offsetY + topRightY - margin / 2, buttonSize + margin * 2,
            topRightStackH});
    const int actionPad = Theme->SlotIconInset;
    const int actionRowW = buttonSize * 3 + buttonGap * 2;
    Bridge->SetBlockedGameRegion(
        2, {offsetX + std::max(0, sprintX - actionPad),
            offsetY + std::max(0, bottomRowY - actionPad),
            actionRowW + actionPad * 2, buttonSize + actionPad * 2});
    if (iso_enabled)
    {
      const int isoRowW = buttonSize * 4 + buttonGap * 3;
      Bridge->SetBlockedGameRegion(
          3, {offsetX + leftMargin, offsetY + isoRowY, isoRowW, buttonSize});
    }
  }

  ResyncActiveJoystick();
}

} // namespace cutum
