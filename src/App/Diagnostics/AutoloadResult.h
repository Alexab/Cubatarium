#pragma once

#include <string_view>

namespace cutum
{

struct AutoloadResult
{
  int code;
  std::string_view reason;
};

constexpr bool CanExportAutoloadCreatures(std::string_view stopReason,
                                          int frames, bool writable)
{
  return stopReason == "ingame_ok" && frames > 0 && writable;
}

constexpr AutoloadResult ResolveAutoloadResult(
    std::string_view stopReason, bool loadingSeen, int frames, int required,
    bool windowCloseCompleted, bool dropPassed, bool hardcorePassed)
{
  if (stopReason == "load_failed")
    return {1, stopReason};
  if (!loadingSeen)
    return {1, "no_loading_screen"};
  if (stopReason != "unknown" && stopReason != "ingame_ok")
    return {1, stopReason};
  if (frames < required)
  {
    // A close after entering the world interrupted the sample. It cannot
    // establish success, and closing a failed load must not hide that failure.
    if (windowCloseCompleted && frames > 0)
      return {1, "window_closed"};
    return {1, "stuck_loading"};
  }
  if (!dropPassed)
    return {1, "player_drop_failed"};
  if (!hardcorePassed)
    return {1, "hardcore_death_failed"};
  return {0, "ingame_ok"};
}

} // namespace cutum
