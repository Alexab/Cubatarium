#ifndef CREATURE_THINK_POLICY_H
#define CREATURE_THINK_POLICY_H

#include <algorithm>
#include <cstddef>

namespace cutum
{

/// How much creature work the current frame can take.
enum class CreatureFrameLoad
{
  Calm,
  /// Streaming is behind or the frame is slow: a slice of the brains.
  Busy,
  /// Both at once: a few brains under a time limit, never none. Brains used to
  /// stop here, and on a machine that is always behind that was permanent:
  /// birds kept their last order and hung against a hillside.
  Hitch,
};

struct CreatureThinkPolicy
{
  static constexpr double kBusyWallMs = 28.0;
  static constexpr double kHitchWallMs = 40.0;

  static constexpr float kNearBlocks = 24.f;
  static constexpr float kMidBlocks = 48.f;

  static constexpr std::size_t kHitchMinPerTick = 4;
  /// Checked after every brain, so one brain always runs.
  static constexpr double kHitchTimeLimitMs = 0.5;

  static CreatureFrameLoad LoadFor(bool streamingRed, double prevWallMs)
  {
    if (streamingRed && prevWallMs > kHitchWallMs)
    {
      return CreatureFrameLoad::Hitch;
    }
    return streamingRed || prevWallMs > kBusyWallMs ? CreatureFrameLoad::Busy
                                                    : CreatureFrameLoad::Calm;
  }

  /// Think every n-th tick: far creatures are hard to tell apart from ones
  /// that decide less often.
  static int StrideFor(float distanceToPlayer)
  {
    return distanceToPlayer <= kNearBlocks ? 1
           : distanceToPlayer <= kMidBlocks ? 2
                                            : 4;
  }

  static std::size_t HitchBudgetFor(std::size_t count)
  {
    return std::min(count, std::max(kHitchMinPerTick, (count + 7) / 8));
  }
};

/// Bodies the player cannot see are moved in fewer, longer steps.
struct CreatureBodyStepPolicy
{
  static constexpr float kFarBlocks = 32.f;
  /// Longest single step; also the longest step of a body on a slow frame, so
  /// a skipped frame never loses simulated time.
  static constexpr float kMaxStepSec = 0.1f;

  static bool MayDefer(float distanceToViewer, bool inViewCone, bool isMount)
  {
    return !isMount && !inViewCone && distanceToViewer > kFarBlocks;
  }

  /// True: keep `pendingSec` for a later frame. The next frame is expected to
  /// be as long as this one; the body must move before the sum passes the cap.
  static bool ShouldWait(float pendingSec, float frameSec)
  {
    return pendingSec + frameSec <= kMaxStepSec;
  }
};

} // namespace cutum

#endif
