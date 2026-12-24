#ifndef PROGRESS_WATCH_H
#define PROGRESS_WATCH_H

#include <glm/glm.hpp>

namespace cutum
{

/// Notices a body that wants to go somewhere and gets nowhere. Judged from an
/// anchor: one that jitters against a wall never stands still.
struct ProgressWatch
{
  static constexpr float kWindowSec = 1.5f;
  static constexpr float kMinProgress = 0.7f;

  glm::vec3 anchor{0.f};
  float sec{0.f};

  void Reset() { sec = 0.f; }

  /// Call on every tick with a wish to move; true once per stalled window.
  bool Stalled(const glm::vec3 &pos, float dt)
  {
    if (sec <= 0.f)
    {
      anchor = pos;
    }
    sec += dt;
    if (sec < kWindowSec)
    {
      return false;
    }
    sec = 0.f;
    return glm::distance(anchor, pos) < kMinProgress;
  }
};

} // namespace cutum

#endif
