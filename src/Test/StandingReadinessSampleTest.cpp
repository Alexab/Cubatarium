#include "World/Streaming/StandingReadinessSample.h"

#include <iostream>
#include <set>
#include <utility>

namespace
{

int gFailures = 0;

void Expect(bool condition, const char *message)
{
  if (!condition)
  {
    std::cerr << "standing_readiness_sample_test: " << message << '\n';
    ++gFailures;
  }
}

} // namespace

int main()
{
  using namespace cutum;
  using Sample = UStandingReadinessSample;
  constexpr int kRadius = 5;
  constexpr int kColumns = 121;
  const glm::ivec2 focus(10, -3);
  const glm::vec2 east(1.f, 0.f), west(-1.f, 0.f);

  std::set<std::pair<int, int>> unfinished{{3, 0}, {0, 4}, {0, 0}, {-2, 1}};
  int asked = 0;
  const auto probe = [&](int dx, int dz)
  {
    ++asked;
    return unfinished.count({dx, dz}) != 0;
  };
  int ahead = 0, behind = 0;

  Sample sample;
  sample.Refresh(focus, kRadius, {1, 1}, probe);
  sample.Count(east, ahead, behind);
  Expect(asked == kColumns && ahead == 3 && behind == 1,
         "the first sample walks the whole ring");

  asked = 0;
  sample.Refresh(focus, kRadius, {1, 1}, probe);
  sample.Count(west, ahead, behind);
  Expect(asked == 0 && ahead == 3 && behind == 1,
         "turning the view asks no column again");
  sample.Count(glm::vec2(0.f), ahead, behind);
  Expect(ahead == 4 && behind == 0, "without a direction everything is ahead");

  // A mesh was published: the change arrives within one pass, in slices.
  unfinished = {{5, 5}};
  int most = 0, total = 0;
  for (int frame = 0; frame < Sample::kSlices; ++frame)
  {
    asked = 0;
    sample.Refresh(focus, kRadius, {1, 2}, probe);
    most = std::max(most, asked);
    total += asked;
  }
  sample.Count(east, ahead, behind);
  Expect(total == kColumns && most <= 3 * 11 && ahead == 1 && behind == 0,
         "a changed world is walked in slices within a few frames");

  // The world changes in the middle of a pass: the pass is repeated.
  sample.Refresh(focus, kRadius, {2, 2}, probe);
  unfinished = {{-5, -5}};
  for (int frame = 0; frame < 2 * Sample::kSlices; ++frame)
  {
    sample.Refresh(focus, kRadius, {3, 2}, probe);
  }
  sample.Count(east, ahead, behind);
  Expect(ahead == 0 && behind == 1, "a change during a pass is not lost");

  asked = 0;
  for (int frame = 0; frame < Sample::kMaxAgeFrames + Sample::kSlices; ++frame)
  {
    sample.Refresh(focus, kRadius, {3, 2}, probe);
  }
  Expect(asked == kColumns, "an unchanged world is still checked twice a second");

  asked = 0;
  sample.Refresh(focus + glm::ivec2(1, 0), kRadius, {3, 2}, probe);
  Expect(asked == kColumns, "a new focus is sampled at once");
  asked = 0;
  sample.Invalidate();
  sample.Refresh(focus + glm::ivec2(1, 0), kRadius, {3, 2}, probe);
  Expect(asked == kColumns, "invalidation forces a full sample");

  UDarkFaceSampleGate gate;
  const glm::vec3 camera(1.f, 2.f, 3.f);
  Expect(gate.NeedsSample(camera, {1, 1}) && !gate.NeedsSample(camera, {1, 1}),
         "an unchanged view is not sampled again");
  Expect(gate.NeedsSample(camera + glm::vec3(0.01f, 0.f, 0.f), {1, 1}) &&
             gate.NeedsSample(camera, {2, 1}) &&
             gate.NeedsSample(camera, {2, 2}),
         "camera, world and meshes each force a sample");
  gate.Invalidate();
  Expect(gate.NeedsSample(camera, {2, 2}), "invalidation forces a sample");
  int samples = 0;
  for (int i = 0; i < 2 * UDarkFaceSampleGate::kMaxAgeFrames; ++i)
  {
    samples += gate.NeedsSample(camera, {2, 2}) ? 1 : 0;
  }
  Expect(samples == 2, "the sample is refreshed on an age limit");

  if (gFailures == 0)
  {
    std::cout << "standing_readiness_sample_test: PASS\n";
  }
  return gFailures == 0 ? 0 : 1;
}
