#include "Activity/CreatureThinkPolicy.h"
#include "Test/TestSupport.h"
#include "World/Math/BlockOverlapRange.h"
#include "World/Math/CollisionVolume.h"
#include "World/Math/GridMath.h"

#include <cmath>
#include <iostream>
#include <random>
#include <vector>

static constexpr cutum::test::FatalExpectations Expect{
    "creature_think_policy_test"};

using namespace cutum;

namespace
{

void TestLoad()
{
  using P = CreatureThinkPolicy;
  Expect(P::LoadFor(false, 16.0) == CreatureFrameLoad::Calm, "calm frame");
  Expect(P::LoadFor(true, 20.0) == CreatureFrameLoad::Busy,
         "streaming behind on a short frame");
  Expect(P::LoadFor(false, 200.0) == CreatureFrameLoad::Busy,
         "slow frame without streaming debt");
  Expect(P::LoadFor(true, 150.0) == CreatureFrameLoad::Hitch, "both at once");
  Expect(P::HitchBudgetFor(0) == 0, "nobody to think");
  Expect(P::HitchBudgetFor(3) == 3, "a few creatures all think on a hitch");
  Expect(P::HitchBudgetFor(12) == 4, "never fewer than four");
  Expect(P::HitchBudgetFor(128) == 16, "an eighth of a crowd");
}

void TestStride()
{
  using P = CreatureThinkPolicy;
  Expect(P::StrideFor(0.f) == 1 && P::StrideFor(24.f) == 1, "near: every tick");
  Expect(P::StrideFor(30.f) == 2, "middle distance: every other tick");
  Expect(P::StrideFor(60.f) == 4, "far: every fourth tick");
}

void TestBodySteps()
{
  using P = CreatureBodyStepPolicy;
  Expect(!P::MayDefer(80.f, true, false), "a visible body moves every frame");
  Expect(!P::MayDefer(10.f, false, false), "a near body moves every frame");
  Expect(!P::MayDefer(80.f, false, true), "a mount moves every frame");
  Expect(P::MayDefer(80.f, false, false), "far and out of view may wait");

  // Whatever the frame time, no simulated time is lost and no step is longer
  // than a slow frame's own step.
  for (const float frame : {0.008f, 0.016f, 0.033f, 0.05f, 0.1f})
  {
    float pending = 0.f, simulated = 0.f, longest = 0.f;
    int steps = 0;
    const int frames = 600;
    for (int i = 0; i < frames; ++i)
    {
      pending += frame;
      if (P::ShouldWait(pending, frame))
      {
        continue;
      }
      longest = std::max(longest, pending);
      simulated += pending;
      pending = 0.f;
      ++steps;
    }
    Expect(std::abs(simulated + pending - frames * frame) < 0.05f,
           "all time is simulated");
    Expect(longest <= P::kMaxStepSec + 1e-4f, "step stays within the cap");
    if (frame <= 0.033f)
    {
      Expect(steps * 2 <= frames, "at least every second step is saved");
    }
  }
}

/// The tight range must visit exactly the overlapping cells the old cube walk
/// found, in the same order (weights are tied by insertion order).
void TestBlockRange()
{
  std::mt19937 rng(7);
  std::uniform_real_distribution<float> pos(-40.f, 40.f);
  std::uniform_real_distribution<float> extent(0.02f, 6.f);
  std::uniform_int_distribution<int> snap(0, 3);
  for (int n = 0; n < 4000; ++n)
  {
    glm::vec3 center(pos(rng), pos(rng), pos(rng));
    glm::vec3 half(extent(rng), extent(rng), extent(rng));
    if (snap(rng) == 0)
    {
      // Exact block and half-block contacts are where rounding goes wrong.
      center = glm::round(center * 2.f) * 0.5f;
      half = glm::max(glm::round(half * 2.f) * 0.5f, glm::vec3(0.5f));
    }
    const int radius =
        static_cast<int>(std::ceil(std::max({half.x, half.y, half.z})));
    const glm::ivec3 cell(WorldCoordToBlockIndex(center.x),
                          WorldCoordToBlockIndex(center.y),
                          WorldCoordToBlockIndex(center.z));
    const auto collect = [&](const glm::ivec3 &lo, const glm::ivec3 &hi)
    {
      std::vector<glm::ivec3> out;
      for (int x = lo.x; x <= hi.x; ++x)
        for (int y = lo.y; y <= hi.y; ++y)
          for (int z = lo.z; z <= hi.z; ++z)
            if (AabbOverlap(center, half, glm::vec3(x, y, z), glm::vec3(0.5f)))
              out.emplace_back(x, y, z);
      return out;
    };
    const BlockOverlapRange range = BlocksTouchingBox(center, half);
    Expect(collect(cell - radius, cell + radius) ==
               collect(range.min, range.max),
           "tight range finds the same cells in the same order");
  }
}

} // namespace

int main()
{
  TestLoad();
  TestStride();
  TestBodySteps();
  TestBlockRange();
  std::cout << "creature_think_policy_test: ok" << std::endl;
  return 0;
}
