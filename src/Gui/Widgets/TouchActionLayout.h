#pragma once

#include "Gui/Core/GuiTypes.h"
#include <algorithm>
#include <array>

namespace cutum
{

// Coordinates are local to the inset-safe viewport. Reserve space above the
// look pad and keep the view button accessible before entering isometric view.
struct TouchActionLayout
{
  int Size;
  int Margin;
  int Gap;
  int Lift;
  int Stick;
  int Top;
  std::array<GuiRect, 4> Items;
};

inline TouchActionLayout MakeTouchActionLayout(int w, int h, int size, int margin,
                                               int gap, int lift, int stick,
                                               int topOffset)
{
  const int edge = std::max(1, std::min(w, h));
  size = std::max(1, std::min({size, w / 10, h / 7}));
  margin = std::min(margin, size / 3);
  gap = std::min(gap, size / 6);
  lift = std::min(lift, size / 6);
  stick = std::min({stick, std::max(stick * 3 / 5, edge / 5),
                    3 * size, (w - 2 * margin - 2 * size - gap) / 2});
  const int pad = std::max(stick, size * 2 + gap);
  const int padY = h - margin - size - gap - pad - lift;
  const int top = std::max(margin, std::min({margin + topOffset, padY - size - gap,
                                             h - 2 * margin - 4 * size - 3 * gap}));
  TouchActionLayout out{size, margin, gap, lift, stick, top, {}};
  for (int i = 0; i < 4; ++i)
    out.Items[i] = {w - margin - size - (4 - i) * (size + gap), top, size, size};
  return out;
}

class TouchPress
{
public:
  bool Begin(int pointer)
  {
    if (pointer < 0 || Owner >= 0)
      return false;
    Owner = pointer;
    return true;
  }
  bool Owns(int pointer) const { return Owner >= 0 && pointer == Owner; }
  bool Cancel()
  {
    const bool active = Owner >= 0;
    Owner = -1;
    return active;
  }

private:
  int Owner{-1};
};

} // namespace cutum
