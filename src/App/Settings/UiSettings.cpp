#include "App/Settings/UiSettings.h"

#include <algorithm>
#include <cctype>

namespace cutum
{

namespace
{

std::string ToLowerAscii(std::string s)
{
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c)
                 { return static_cast<char>(std::tolower(c)); });
  return s;
}

} // namespace

ControlScheme ControlSchemeFromString(const std::string &value)
{
  const std::string key = ToLowerAscii(value);
  if (key == "cubatarium")
  {
    return ControlScheme::Cubatarium;
  }
  if (key == "classic" || key == "minecraft") // "minecraft" deprecated alias
  {
    return ControlScheme::Classic;
  }
  return ControlScheme::Classic;
}

const char *ControlSchemeToString(ControlScheme scheme)
{
  switch (scheme)
  {
  case ControlScheme::Cubatarium:
    return "cubatarium";
  case ControlScheme::Classic:
  default:
    return "classic";
  }
}

HudVitalsLayout HudVitalsLayoutFromString(const std::string &value)
{
  const std::string key = ToLowerAscii(value);
  if (key == "top_left")
  {
    return HudVitalsLayout::TopLeft;
  }
  if (key == "bottom_dock")
  {
    return HudVitalsLayout::BottomDock;
  }
  return HudVitalsLayout::BottomCenter;
}

const char *HudVitalsLayoutToString(HudVitalsLayout layout)
{
  switch (layout)
  {
  case HudVitalsLayout::TopLeft:
    return "top_left";
  case HudVitalsLayout::BottomDock:
    return "bottom_dock";
  case HudVitalsLayout::BottomCenter:
  default:
    return "bottom_center";
  }
}

HudVitalsStyle HudVitalsStyleFromString(const std::string &value)
{
  const std::string key = ToLowerAscii(value);
  if (key == "segments")
  {
    return HudVitalsStyle::Segments;
  }
  if (key == "unit_frame")
  {
    return HudVitalsStyle::UnitFrame;
  }
  if (key == "numeric")
  {
    return HudVitalsStyle::Numeric;
  }
  return HudVitalsStyle::Bars;
}

const char *HudVitalsStyleToString(HudVitalsStyle style)
{
  switch (style)
  {
  case HudVitalsStyle::Segments:
    return "segments";
  case HudVitalsStyle::UnitFrame:
    return "unit_frame";
  case HudVitalsStyle::Numeric:
    return "numeric";
  case HudVitalsStyle::Bars:
  default:
    return "bars";
  }
}

} // namespace cutum
